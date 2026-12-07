// Both ways through intents_module, and only through it. evm.rpc.configure: another app's
// backend asks (tests/fixtures/rpc_configure_requester, which `nix run .#ui-tests` installs
// beside this app), the person confirms the chooser, Basecamp raises this app, and
// EthRpcUiBackend::deliver answers the hand-off. evm.verified_routing.operate: this app's
// backend asks, and the same fixture provides it, answering as each test tells it. ui-tests run
// with --intents-attention interactive, so a request opens only soon after a click in the
// asking app's screen; each ask follows one, as a person's would. The last test restarts
// intents_module.
import { readdirSync, readFileSync } from "node:fs";
import { join, resolve } from "node:path";

const root = process.env.LOGOS_QT_MCP || new URL("../result-mcp", import.meta.url).pathname;
const { test, run } = await import(resolve(root, "test-framework/framework.mjs"));

const APP = "eth_rpc_ui";
const REQUESTER = "rpc_configure_requester";

function sessionLog() {
  const logs = join(process.env.BASECAMP_TEST_USER_DIR, "logs");
  const file = readdirSync(logs).filter((f) => /^basecamp_.*\.log$/.test(f)).sort().pop();
  if (!file) throw new Error(`no session log in ${logs}`);
  return readFileSync(join(logs, file), "utf8");
}

async function find(app, objectName) {
  return ((await app.findByProperty("objectName", objectName)).matches ?? [])[0] ?? null;
}

async function requireObject(app, objectName, timeout = 30000) {
  let match = null;
  await app.waitFor(async () => {
    match = await find(app, objectName);
    if (!match) throw new Error(`no ${objectName}`);
  }, { timeout, interval: 250, description: `${objectName} to exist` });
  return match;
}

async function evalOn(app, objectName, expression) {
  const match = await requireObject(app, objectName);
  const res = await app.inspector.send("evaluate", { objectId: match.id, expression });
  if (res.error) throw new Error(`evaluate("${expression}") on ${objectName}: ${res.error}`);
  return res.result;
}

async function click(app, objectName) {
  const target = await requireObject(app, objectName);
  await app.inspector.send("click", { objectId: target.id });
}

// A click on text in the app that does nothing: the next request its backend makes opens.
async function clickInApp(app) {
  const match = ((await app.findByProperty("text", "Enabled networks")).matches ?? [])[0];
  if (!match) throw new Error("no 'Enabled networks'");
  await app.inspector.send("click", { objectId: match.id });
}

const requester = (app, expression) => evalOn(app, "requester.root", expression);
const routing = async (app) => JSON.parse(await evalOn(app, "ethRpcRoot", "root.backend.routingJson"));

// A module's process, by the plugin it maps, as Basecamp's own tests find it. Linux only.
function pidMapping(plugin) {
  for (const entry of readdirSync("/proc")) {
    if (!/^\d+$/.test(entry)) continue;
    let maps = "";
    try { maps = readFileSync(`/proc/${entry}/maps`, "utf8"); } catch { continue; }
    if (maps.includes(plugin)) return Number(entry);
  }
  return null;
}
const intentsModulePid = () => pidMapping("intents_module_plugin");

async function waitForValue(app, objectName, expression, expected, description, timeout = 15000) {
  let last;
  await app.waitFor(async () => {
    last = await evalOn(app, objectName, expression);
    if (last !== expected) throw new Error(`${expression}: ${last}`);
  }, { timeout, interval: 250, description });
}

// Basecamp's sidebar anchors live in its own engine, where `backend` is.
async function showApp(app, name) {
  await click(app, `sidebar.app.${name}`);
  await waitForValue(app, `sidebar.app.${REQUESTER}`, "backend.currentVisibleApp", name, `${name} in front`);
}

// This app in front, a click in it, and the ask; the chooser offers the requester, which is
// picked. Returns how many deliveries the requester had before.
async function askRouting(app) {
  const before = await requester(app, "backend.delivered");
  await showApp(app, APP);
  await clickInApp(app);
  await evalOn(app, "ethRpcRoot", "root.operateVerifiedRouting()");
  await confirmChooser(app);
  return before;
}

async function routingEnds(app) {
  let s = {};
  await app.waitFor(async () => {
    s = await routing(app);
    if (s.state === "asking" || s.state === "waiting") throw new Error(JSON.stringify(s));
  }, { timeout: 20000, interval: 250, description: "the answer to evm.verified_routing.operate" });
  return s;
}

async function confirmChooser(app) {
  await app.waitFor(async () => {
    const dialog = await find(app, "intentChooserDialog");
    const open = dialog && (await app.inspector.send("evaluate", { objectId: dialog.id, expression: "visible" })).result;
    if (open !== true) throw new Error("no chooser");
  }, { timeout: 15000, interval: 250, description: "the chooser" });
  await click(app, "intentChooserConfirm");
}

test("intents: the app's and the requester's backends are up", async (app) => {
  await waitForValue(app, "ethRpcRoot", "root.ready && root.backend.statusText", "Ready",
    "eth_rpc_ui's backend to reach eth_rpc_module", 60000);
  await showApp(app, REQUESTER);
  await waitForValue(app, "requester.status", "text", "Status: idle", "the requester's backend", 60000);
});

test("intents: evm.rpc.configure raises the app, and the backend answers ok", async (app) => {
  await click(app, "requester.ask");
  await confirmChooser(app);
  await waitForValue(app, `sidebar.app.${REQUESTER}`, "backend.currentVisibleApp", APP, "eth_rpc_ui raised");
  await waitForValue(app, "requester.status", "text", "Status: #1 ok", "the requester's result");
  const log = sessionLog();
  if (!log.includes(`${APP}: evm.rpc.configure for`))
    throw new Error("the backend did not say it took evm.rpc.configure");
  const dropped = log.split("\n").find((l) => l.includes(`dropped a response from ${APP}_backend`));
  if (dropped) throw new Error(dropped);
});

// The backend stopped while intents_module delivers, so the delivery is taken too late and the
// answer refused. A hand-off isn't answered again: the refusal is logged, once.
test("intents: an answer to evm.rpc.configure that intents_module refuses is logged, not retried", async (app) => {
  const pid = pidMapping(`${APP}_backend_plugin`);
  if (!pid) throw new Error(`no ${APP}_backend process`);
  const said = `${APP}: intents_module did not take the answer to evm.rpc.configure`;
  const before = sessionLog().split("\n").filter((l) => l.includes(said)).length;
  await showApp(app, REQUESTER);
  await click(app, "requester.ask");
  process.kill(pid, "SIGSTOP");
  try {
    await confirmChooser(app);
    // intents_module gives a provider 5 s to take a delivery.
    await new Promise((r) => setTimeout(r, 8000));
  } finally {
    process.kill(pid, "SIGCONT");
  }
  await app.waitFor(async () => {
    if (sessionLog().split("\n").filter((l) => l.includes(said)).length <= before) throw new Error("not logged");
  }, { timeout: 20000, interval: 250, description: "the refused answer in the log" });
  await new Promise((r) => setTimeout(r, 3000));
  const log = sessionLog().split("\n");
  const refused = log.filter((l) => l.includes(said));
  if (refused.length !== before + 1) throw new Error(`logged ${refused.length - before} times`);
  if (!refused[refused.length - 1].includes("refused")) throw new Error(refused[refused.length - 1]);
  const dropped = log.filter((l) => l.includes(`dropped a response from ${APP}_backend`));
  if (dropped.length !== 1) throw new Error(`intents_module dropped ${dropped.length} answers`);
  if (/ok$/.test(await evalOn(app, "requester.status", "text"))) throw new Error("the requester heard ok");
});

test("intents: an ask with no click in the app before it waits, unseen", async (app) => {
  await showApp(app, APP);
  await new Promise((r) => setTimeout(r, 2500));
  await evalOn(app, "ethRpcRoot", "root.operateVerifiedRouting()");
  for (let i = 0; i < 8; ++i) {
    await new Promise((r) => setTimeout(r, 500));
    const s = await routing(app);
    if (s.state !== "waiting" && s.state !== "asking") throw new Error(JSON.stringify(s));
    const dialog = await find(app, "intentChooserDialog");
    if (dialog && (await app.inspector.send("evaluate", { objectId: dialog.id, expression: "visible" })).result === true)
      throw new Error("it opened with no click");
  }
});

test("intents: the backend asks for evm.verified_routing.operate, and a refusal is said in words", async (app) => {
  await requester(app, `backend.setAnswer("evm.verified_routing.operate", false, "failed")`);
  const before = await askRouting(app);
  const s = await routingEnds(app);
  if (s.state !== "error" || s.error !== "failed") throw new Error(JSON.stringify(s));
  if (await requester(app, "backend.delivered") !== before + 1) throw new Error("the requester was not asked once");
  const last = JSON.parse(await requester(app, "backend.lastJson"));
  if (last.intent !== "evm.verified_routing.operate" || last.requester !== `${APP}_backend`)
    throw new Error(`delivered ${JSON.stringify(last)}`);
  const note = await evalOn(app, "ethRpcRoot", "root.routingNote");
  if (note !== "That request did not go through (failed).") throw new Error(`the note: ${note}`);
});

test("intents: a taken evm.verified_routing.operate leaves no note", async (app) => {
  await requester(app, `backend.setAnswer("evm.verified_routing.operate", true, "")`);
  await askRouting(app);
  const s = await routingEnds(app);
  if (s.state !== "ok") throw new Error(JSON.stringify(s));
  if (await evalOn(app, "ethRpcRoot", "root.routingNote") !== "") throw new Error("a note after a hand-off that went through");
  const dropped = sessionLog().split("\n").find((l) => l.includes(`dropped a response from ${REQUESTER}_backend`));
  if (dropped) throw new Error(dropped);
});

// Closing the app unloads its backend, which withdraws the routing ask it left open: the
// provider's late answer is refused. It reopens the app.
test("intents: closing the app withdraws its open ask", async (app) => {
  await requester(app, `backend.setAnswer("evm.verified_routing.operate", false, "hold")`);
  const before = await askRouting(app);
  await app.waitFor(async () => {
    if (await requester(app, "backend.delivered") !== before + 1) throw new Error("not delivered yet");
    const s = await routing(app);
    if (s.state !== "waiting") throw new Error(JSON.stringify(s));
  }, { timeout: 20000, interval: 250, description: "the requester holding the request" });
  try {
    // Basecamp's own backend, in the chooser's context.
    await evalOn(app, "intentChooserConfirm", `(backend.unloadUiModule("${APP}"), true)`);
    await app.waitFor(async () => {
      if (!sessionLog().includes(`Module unloaded: ${APP}_backend`)) throw new Error("not yet");
    }, { timeout: 20000, interval: 250, description: "the app's backend unloaded" });
    const responds = await requester(app, "backend.responds");
    await requester(app, `(backend.answerHeld(true, ""), true)`);
    await app.waitFor(async () => {
      if (await requester(app, "backend.responds") <= responds) throw new Error("not yet");
    }, { timeout: 20000, interval: 250, description: "intents_module's word on the late answer" });
    const r = await requester(app, "backend.lastRespond");
    if (r !== "refused") throw new Error(`the late answer to the closed app's ask was ${r}`);
  } finally {
    await evalOn(app, "intentChooserConfirm", `(backend.loadUiModule("${APP}"), true)`);
    await waitForValue(app, "ethRpcRoot", "root.ready && root.backend.statusText", "Ready", "the app open again", 60000);
  }
});

// An ask whose request() call is still on its way when the app closes: the unload waits for the
// reply and withdraws what intents_module took. Before, the reply found no backend, and the request
// stayed with intents_module, to open at the next click in the app. intents_module is stopped
// (SIGSTOP) so the call is sure to be on its way. It reopens the app.
test("intents: closing the app while its ask is on its way withdraws it once intents_module takes it", async (app) => {
  await requester(app, `backend.setAnswer("evm.verified_routing.operate", true, "")`);
  const delivered = await requester(app, "backend.delivered");
  await showApp(app, APP);
  await clickInApp(app);
  const unloaded = () => (sessionLog().match(new RegExp(`Module unloaded: ${APP}_backend`, "g")) ?? []).length;
  const before = unloaded();
  let early = false;
  const pid = intentsModulePid();
  if (!pid) throw new Error("no intents_module process");
  process.kill(pid, "SIGSTOP");
  let stopped = true;
  const resume = () => { if (stopped) { stopped = false; process.kill(pid, "SIGCONT"); } };
  // Let it go on whatever waits for it meanwhile: Basecamp's own calls to it would wait too.
  const timer = setTimeout(resume, 2500);
  try {
    await evalOn(app, "ethRpcRoot", "root.operateVerifiedRouting()");
    await app.waitFor(async () => {
      const s = await routing(app);
      if (s.state !== "asking") throw new Error(JSON.stringify(s));
    }, { timeout: 2000, interval: 100, description: "the ask on its way" });
    await evalOn(app, "intentChooserConfirm", `(backend.unloadUiModule("${APP}"), true)`);
    // Still loaded while its ask is on its way: the unload waits for the reply.
    await new Promise((r) => setTimeout(r, 1500));
    early = unloaded() > before;
    await new Promise((r) => setTimeout(r, 1500));
  } finally {
    clearTimeout(timer);
    resume();
  }
  if (early) throw new Error("the backend unloaded with its ask still on its way, so nothing could withdraw it");
  await app.waitFor(async () => {
    if (unloaded() <= before) throw new Error("not yet");
  }, { timeout: 30000, interval: 250, description: "the app's backend unloaded" });
  await evalOn(app, "intentChooserConfirm", `(backend.loadUiModule("${APP}"), true)`);
  await waitForValue(app, "ethRpcRoot", "root.ready && root.backend.statusText", "Ready", "the app open again", 60000);
  // A click in the app opens what it asked before it closed, if intents_module still holds it.
  await showApp(app, APP);
  await clickInApp(app);
  for (let k = 0; k < 16; ++k) {
    await new Promise((r) => setTimeout(r, 250));
    const shown = JSON.parse(await evalOn(app, "intentChooserConfirm",
      `JSON.stringify({ visible: root.visible, intent: d.intentName })`));
    if (shown.visible && shown.intent === "evm.verified_routing.operate")
      throw new Error("the ask made as the app closed is still open, and opened at the next click");
  }
  if (await requester(app, "backend.delivered") !== delivered) throw new Error("the requester got the closed app's ask");
});

// Last: Basecamp loads intents_module again, and the request it held is gone with it.
test("intents: a request intents_module held ends as failed when it starts over", async (app) => {
  await requester(app, `backend.setAnswer("evm.verified_routing.operate", false, "hold")`);
  const before = await askRouting(app);
  await app.waitFor(async () => {
    if (await requester(app, "backend.delivered") !== before + 1) throw new Error("not delivered yet");
    const s = await routing(app);
    if (s.state !== "waiting") throw new Error(JSON.stringify(s));
  }, { timeout: 20000, interval: 250, description: "the requester holding the request" });
  const pid = intentsModulePid();
  if (!pid) throw new Error("no intents_module process");
  process.kill(pid, "SIGKILL");
  let s = {};
  await app.waitFor(async () => {
    s = await routing(app);
    if (s.state === "waiting") throw new Error("still waiting");
  }, { timeout: 60000, interval: 500, description: "the held request to end" });
  if (s.state !== "error" || s.error !== "failed") throw new Error(JSON.stringify(s));
  const note = await evalOn(app, "ethRpcRoot", "root.routingNote");
  if (note !== "That request did not go through (failed).") throw new Error(`the note: ${note}`);
  if (!sessionLog().includes(`${APP}: intents_module started over`))
    throw new Error("the backend did not say intents_module started over");
});

run();
