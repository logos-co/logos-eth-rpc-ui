// At a phone's width the page is one column that scrolls down, and nothing on it reaches
// past the view's right edge or the edge of the box it sits in; its dialogs are sheets
// across the bottom and its dropdowns open as sheets in a phone-wide window. Widened
// again, the rows are one line each. Every test file shares one window size, so this
// narrows the view itself. Run with `nix run .#ui-tests`.
import { resolve } from "node:path";

const root = process.env.LOGOS_QT_MCP || new URL("../result-mcp", import.meta.url).pathname;
const { test, run } = await import(resolve(root, "test-framework/framework.mjs"));

// What the app gets in a 390 px window beside Basecamp's sidebar.
const PHONE = 290;

// Evaluated in the context of the object, so the view's ids resolve.
async function evalOn(app, objectName, expression) {
  const match = ((await app.findByProperty("objectName", objectName)).matches ?? [])[0];
  if (!match) throw new Error(`no ${objectName}`);
  const res = await app.inspector.send("evaluate", { objectId: match.id, expression });
  if (res.error) throw new Error(res.error);
  return res.result;
}
const view = (app, expression) => evalOn(app, "ethRpcRoot", expression);

async function until(app, expression, description, timeout = 15000) {
  let last;
  await app.waitFor(async () => {
    last = await view(app, expression);
    if (last !== true) throw new Error(`${expression}: ${last}`);
  }, { timeout, interval: 250, description });
}

// The outermost visible items, from `start` down, whose right edge passes the view's, or the
// right edge of the bordered box they sit in: a frame, a field, the dialog. A sideways
// scroller's content is its own. With `paint`, also the texts that paint past their own box.
const pastTheEdge = (start = "root", paint = false) => `(function () {
  var out = [];
  function name(it) {
    return (it.objectName ? it.objectName + " " : "")
         + String(it).replace(/\\(0x.*$/, "").replace(/_QMLTYPE_\\d+/, "");
  }
  function bordered(it) {
    if (it.border !== undefined && it.border !== null && it.border.width > 0) return true;
    var bg = it.backgroundItem;
    return bg !== undefined && bg !== null && bg.border !== undefined && bg.border.width > 0;
  }
  function walk(it, limit, box) {
    if (!it || !it.visible || it.width <= 0) return;
    var right = it.mapToItem(root, 0, 0).x + it.width;
    if (right > limit + 1) {
      out.push(name(it) + " to " + Math.round(right) + " past " + box + " at " + Math.round(limit));
      return;
    }
    if (it.contentWidth !== undefined && it.flickableDirection !== undefined && it.contentWidth > it.width + 1)
      return;
    if (${paint} && it.elide !== undefined && it.cursorPosition === undefined && it.text !== "" && !it.clip
        && it.elide === Text.ElideNone && it.contentWidth > it.width + 1) {
      out.push(name(it) + " '" + String(it.text).slice(0, 40) + "' paints " + Math.round(it.contentWidth)
               + " in " + Math.round(it.width));
      return;
    }
    var b = bordered(it);
    // A frame's content stays inside its padding, not just inside its border.
    var inner = name(it).indexOf("LogosFrame") >= 0 && it.rightPadding !== undefined
              ? right - it.rightPadding : right;
    for (var i = 0; i < it.children.length; i++) {
      var c = it.children[i];
      walk(c, !b ? limit : c === it.background ? right : inner, b ? name(it) : box);
    }
  }
  walk(${start}, root.width, "the view");
  return JSON.stringify(out);
})()`;

// Laid out again after a change, then nothing past the edge.
async function nothingPastTheEdge(app, what, start = "root", paint = false) {
  let past = [];
  await app.waitFor(async () => {
    past = JSON.parse(await view(app, pastTheEdge(start, paint)));
    if (past.length) throw new Error(past.join(", "));
  }, { timeout: 5000, interval: 250, description: `${what} inside the view` });
}

async function narrow(app) {
  await view(app, `root.anchors.fill = undefined; root.width = ${PHONE}`);
  await until(app, `root.width === ${PHONE}`, "the view narrowed");
}
async function widen(app) {
  await view(app, "root.anchors.fill = root.parent");
  await until(app, "root.width > 800", "the view as wide as its window");
}

test("narrow width: the roster, the chain and its beacon providers are read", async (app) => {
  await until(app, "root.ready && root.chains.length > 0 && root.chain !== null && root.beaconLoaded"
                 + " && root.beaconProviders.length > 0", "the roster and the providers", 60000);
});

test("narrow width: a configured chain fits a phone", async (app) => {
  await narrow(app);
  await nothingPastTheEdge(app, "the page");
  // The parts beside a title or a field went under it.
  if (await evalOn(app, "chainLine", "wrapped") !== true) throw new Error("Add chain by id still beside the picker");
  // The chain's name and kind keep their room: what is beside them goes under first.
  if (await evalOn(app, "chainTitle", "lineCount") !== 1) throw new Error("the chain's name is broken over lines");
});

// The switch's label is its own text, so it wraps; a press on it still turns routing on and off.
test("narrow width: a verdict, its action and the routing note fit a phone", async (app) => {
  const label = ((await app.findByProperty("objectName", "verifiedProxyLabel")).matches ?? [])[0];
  if (!label) throw new Error("no verifiedProxyLabel");
  // A click lands where the label is on screen, so it is scrolled into view first.
  await view(app, `(function () {
    var f = page.contentItem, y = verifiedLabel.mapToItem(f.contentItem, 0, 0).y;
    f.contentY = Math.max(0, Math.min(y - 40, f.contentHeight - f.height)); return f.contentY })()`);
  await app.inspector.send("click", { objectId: label.id });
  await until(app, "root.chain.verifiedProxyMode === 'required' && verifiedSwitch.checked",
              "routing on from its label");
  await until(app, "root.verdict.mode !== undefined", "a verdict", 30000);
  await view(app, "root.routingNote = 'Nothing on this device offers to do that — follow the note above.'");
  await nothingPastTheEdge(app, "the verdict");
  await view(app, "root.routingNote = ''");
  await app.inspector.send("click", { objectId: label.id });
  await until(app, "root.chain.verifiedProxyMode === 'off' && !verifiedSwitch.checked", "routing off from its label");
});

test("narrow width: a beacon provider's test result fits a phone", async (app) => {
  await view(app, "root.backend.testBeaconProvider(root.selectedChainId, root.beaconProviders[0].id)");
  await until(app, "root.beaconProbe.pending !== true && root.beaconProbe.ok !== undefined",
              "the provider's test", 60000);
  await nothingPastTheEdge(app, "the test result");
});

test("narrow width: errors and a chain with no configuration fit a phone", async (app) => {
  await view(app, "root.addChainError = 'Enter a chain id: a whole number from 1 to 2147483647.'");
  await view(app, "root.backend.setEndpoint(root.selectedChainId, '')");
  await until(app, "root.backend.lastError.length > 0", "the backend's error");
  await nothingPastTheEdge(app, "the errors");
  await view(app, "root.addChainError = ''; root.backend.selectChain(999)");
  await until(app, "root.chain !== null && root.chain.chainId === 999 && !root.chain.configured",
              "chain 999, not configured");
  await nothingPastTheEdge(app, "a chain with no configuration");
  await view(app, "root.backend.selectChain(1)");
  await until(app, "root.chain !== null && root.chain.chainId === 1", "chain 1 again");
});

// A dialog measures the page it sits in: a sheet across the bottom of a phone-wide one.
test("narrow width: the dialogs are sheets that fit a phone", async (app) => {
  for (const dialog of ["removeChainDialog", "removeBeaconProviderDialog"]) {
    await view(app, `root.beaconRemoveId = root.beaconProviders[0].id; ${dialog}.open()`);
    await until(app, `${dialog}.opened`, `${dialog} open`, 5000);
    if (await view(app, `${dialog}.sheet`) !== true) throw new Error(`${dialog} is not a sheet`);
    // A dialog sits in the window's overlay, not in the page: measured from its own items.
    await nothingPastTheEdge(app, dialog, `${dialog}.background.parent`);
    await nothingPastTheEdge(app, `${dialog}'s body`, `${dialog}.contentItem`, true);
    await nothingPastTheEdge(app, `${dialog}'s buttons`, `${dialog}.footer`, true);
    await view(app, `${dialog}.close()`);
    await until(app, `!${dialog}.visible`, `${dialog} closed`, 5000);
  }
});

// A dropdown measures its window's overlay, so that is what is narrowed here. The view does
// not import QtQuick.Controls, so the overlay is found among the window's top items.
const OVERLAY = `(function () {
  var top = root;
  while (top.parent) top = top.parent;
  for (var i = 0; i < top.children.length; i++)
    if (String(top.children[i]).indexOf("QQuickOverlay") === 0) return top.children[i];
  return null;
})()`;

test("narrow width: in a phone-wide window the dropdowns are sheets", async (app) => {
  const full = await view(app, `${OVERLAY}.width`);
  if (!(full > 0)) throw new Error(`no overlay: ${full}`);
  await view(app, `${OVERLAY}.width = 360`);
  try {
    for (const picker of ["networkScopePicker", "chainPicker", "networkKindPicker"]) {
      await evalOn(app, picker, "popup.open()");
      try {
        await app.waitFor(async () => {
          if (await evalOn(app, picker, "popup.visible && sheet") !== true) throw new Error("not a sheet");
        }, { timeout: 5000, interval: 100, description: `${picker} as a sheet` });
      } finally {
        await evalOn(app, picker, "popup.close()");
      }
      await app.waitFor(async () => {
        if (await evalOn(app, picker, "popup.visible") !== false) throw new Error("still open");
      }, { timeout: 5000, interval: 100, description: `${picker} closed` });
    }
  } finally {
    await view(app, `${OVERLAY}.width = ${full}`);
  }
});

test("narrow width: widened again, the dialogs and dropdowns are not sheets", async (app) => {
  await widen(app);
  for (const dialog of ["removeChainDialog", "removeBeaconProviderDialog"]) {
    await view(app, `${dialog}.open()`);
    await until(app, `${dialog}.opened`, `${dialog} open`, 5000);
    if (await view(app, `${dialog}.sheet`) !== false) throw new Error(`${dialog} is a sheet on a wide page`);
    await view(app, `${dialog}.close()`);
    await until(app, `!${dialog}.visible`, `${dialog} closed`, 5000);
  }
  for (const picker of ["networkScopePicker", "chainPicker", "networkKindPicker"]) {
    await evalOn(app, picker, "popup.open()");
    await app.waitFor(async () => {
      if (await evalOn(app, picker, "popup.visible") !== true) throw new Error("not open");
    }, { timeout: 5000, interval: 100, description: `${picker} open` });
    const sheet = await evalOn(app, picker, "sheet");
    await evalOn(app, picker, "popup.close()");
    if (sheet !== false) throw new Error(`${picker} is a sheet in a wide window`);
  }
});

test("narrow width: widened again, the rows are one line and nothing passes the edge", async (app) => {
  await nothingPastTheEdge(app, "the page");
  if (await evalOn(app, "chainLine", "wrapped") !== false) throw new Error("Add chain by id under the picker");
  if (await evalOn(app, "headerLine", "wrapped") !== false) throw new Error("the verdict under the title");
});

// On a desktop the page looks as it did before it could narrow: the kind badge right after
// the chain's name, and the routing switch's label where the switch's own label would be.
const left = (app, name) => evalOn(app, name, "mapToItem(null, 0, 0).x");

test("narrow width: widened again, the kind badge sits right after the chain's name", async (app) => {
  if (await evalOn(app, "chainTitle", "lineCount") !== 1) throw new Error("the chain's name is broken over lines");
  const titleEnd = await evalOn(app, "chainTitle", "mapToItem(null, 0, 0).x + contentWidth");
  const gap = (await left(app, "chainKindBadge")) - titleEnd;
  const small = await view(app, "Theme.spacing.small");
  if (Math.abs(gap - small) > 1) throw new Error(`the kind badge is ${Math.round(gap)} px after the chain's name, not ${small}`);
});

test("narrow width: widened again, the routing label sits where the switch's own would", async (app) => {
  const own = await evalOn(app, "verifiedProxySwitch", "leftPadding + indicator.width + spacing");
  const at = (await left(app, "verifiedProxyLabel")) - (await left(app, "verifiedProxySwitch"));
  if (Math.abs(at - own) > 1) throw new Error(`the routing label is ${Math.round(at)} px into the line, the switch's own at ${own}`);
});

// The label toggles routing for every wallet on the device, so only the label itself may: a
// press on the empty line past it is a press on nothing.
test("narrow width: widened again, a press beside the routing label toggles nothing", async (app) => {
  const line = ((await app.findByProperty("objectName", "verifiedProxyLine")).matches ?? [])[0];
  if (!line) throw new Error("no verifiedProxyLine");
  await view(app, `(function () {
    var f = page.contentItem, y = verifiedLabel.mapToItem(f.contentItem, 0, 0).y;
    f.contentY = Math.max(0, Math.min(y - 40, f.contentHeight - f.height)); return f.contentY })()`);
  // The inspector presses the middle of the line: past the label's words on a desktop.
  const words = await view(app, "verifiedLabel.mapToItem(null, 0, 0).x + verifiedLabel.contentWidth");
  const middle = await evalOn(app, "verifiedProxyLine", "mapToItem(null, 0, 0).x + width / 2");
  if (!(words < middle)) throw new Error(`the label's words end at ${words}, past the line's middle at ${middle}`);
  const mode = await view(app, "root.chain.verifiedProxyMode");
  await app.inspector.send("click", { objectId: line.id });
  let after = mode;
  for (let i = 0; i < 8 && after === mode; i++) {
    await new Promise((r) => setTimeout(r, 250));
    after = await view(app, "root.chain.verifiedProxyMode");
  }
  if (after !== mode) {
    await view(app, `root.backend.setVerifiedProxyMode(root.selectedChainId, "${mode}")`);
    throw new Error(`a press beside the label turned routing ${after}`);
  }
});

run();
