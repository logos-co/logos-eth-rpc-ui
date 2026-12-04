import QtQuick 2.15
import QtQuick.Layouts 1.15
import Logos.Controls
import Logos.Layouts
import Logos.Theme

// Ethereum RPC — the endpoints and the verified-routing mode every Logos wallet on this
// device shares.
//
// This store is DEVICE-WIDE: eth_rpc_module persists chains.json in its own instance
// directory, and a wallet's Settings sheet is the wrong place to edit it — the wallet
// configures the wallet. Nothing here reaches an account, a balance or a key.
//
// Two things NOT to do in this directory, both of which break at runtime rather than at build
// time: do not ship a src/qml/qmldir (the builder generates one carrying this module's private
// URI), and do not create a src/qml/Logos/ directory (the host reserves that prefix).
//
// Rendering rule: every item showing a string this view did not author sets
// `textFormat: Text.PlainText`. LogosText is a bare Text with no textFormat, i.e. Qt's AutoText
// HTML autodetection — an endpoint URL or an error message containing markup would otherwise
// render as markup.
Item {
    id: root
    objectName: "ethRpcRoot"
    anchors.fill: parent

    // Paint the surface. Without this the QQuickWidget's white clear colour shows through and
    // LogosText's default (light) colour renders white-on-white.
    Rectangle { anchors.fill: parent; color: Theme.palette.background }

    readonly property var backend: logos.module("eth_rpc_ui")

    // Must be a writable property fed by the signal, NOT a binding: a binding containing a
    // function call evaluates once at creation, before ui-host has finished handing over, and
    // then latches false forever.
    property bool ready: false

    // Refusals this view authored itself, kept apart from the backend's lastError so one
    // does not silently overwrite the other.
    property string addChainError: ""

    // What came back from asking for the verified proxy, when it is worth saying. Empty is
    // the normal state: a request that reached a provider hands the user over to it, so this
    // screen is not the one they are looking at.
    property string routingNote: ""

    // The beacon provider the removal dialog is asking about.
    property string beaconRemoveId: ""
    // The endpoint just asked for, as beacon_api will store it. The add form is cleared once it
    // is listed; a refusal leaves the form as typed, next to the error.
    property string beaconAddPending: ""

    Connections {
        target: logos
        function onViewModuleReadyChanged(moduleName, isReady) {
            if (moduleName === "eth_rpc_ui") root.ready = isReady && root.backend !== null
        }

        // Endpoints and verified-routing mode are what this app is; being brought here IS
        // the request, so answer at once. `handoff: true` leaves the user here afterwards.
        // Basecamp's QML intent path, which eth_wallet_ui still asks on from its view. Through
        // intents_module the backend's deliver() answers instead.
        function onIntentRequested(requestId, intent, params, requesterName) {
            if (intent !== "evm.rpc.configure") return
            logos.respond(requestId, true, ({}), "")
        }
    }

    // Ask whoever provides verified routing to take over. The note above stays on screen
    // whatever happens — it is the instruction to follow by hand, and it is the only thing
    // left if nothing can service this.
    function operateVerifiedRouting() {
        root.routingNote = ""
        logos.request("evm.verified_routing.operate", ({}), function (res) {
            if (res.ok) return
            // `cancelled` is the user saying no, not a failure to report back at them.
            if (res.error === "cancelled") return
            root.routingNote = res.error === "unavailable"
                ? "Nothing on this device offers to do that — follow the note above."
                : "That request did not go through (" + res.error + ")."
        })
    }

    function j(text, fallback) {
        try { return JSON.parse(text && text.length ? text : fallback) }
        catch (e) { return JSON.parse(fallback) }
    }

    readonly property var chains: ready ? j(backend.chainsJson, "[]") : []
    readonly property string networkScope: ready ? backend.networkScope : "mainnets"
    readonly property var mainnetChains: chains.filter(function(c) { return c.testnet === false })
    readonly property var testnetChains: chains.filter(function(c) { return c.testnet === true })
    readonly property var unknownChains: chains.filter(function(c) { return c.testnet === undefined })
    readonly property int selectedChainId: ready ? backend.selectedChainId : 0
    readonly property var verdict: ready ? j(backend.verdictJson, "{}") : ({})
    readonly property var probe: ready ? j(backend.probeJson, "{}") : ({})
    readonly property var beacon: ready ? j(backend.beaconJson, "{}") : ({})
    readonly property var beaconProbe: ready ? j(backend.beaconProbeJson, "{}") : ({})
    // Read for the SELECTED chain only once the backend says so; until then it is the last one's.
    readonly property bool beaconLoaded: beacon.chainId !== undefined
                                         && beacon.chainId === selectedChainId
    readonly property var beaconProviders: beaconLoaded && beacon.providers !== undefined
                                           ? beacon.providers : []
    readonly property int beaconEnabledCount:
        beaconProviders.filter(function (p) { return p.enabled === true }).length
    // The verified proxy's own test (vp#21's beaconUrlsFromModule): a proxy set, or one required.
    readonly property bool beaconProxied: beaconLoaded
        && (beacon.proxyRequired === true || (beacon.proxy !== undefined && beacon.proxy.length > 0))
    // Edits go through the same "save an endpoint first" gate as the rest of the form.
    readonly property bool beaconEditable: ready && chain !== null && chain.configured === true
                                           && beaconLoaded && beacon.error === undefined
    // Moves only when the STORED transport does, so a health refresh does not wipe an edit.
    readonly property string beaconTransportKey: beaconLoaded
        ? [beacon.chainId, beacon.proxy, beacon.proxyRequired, beacon.timeoutSecs].join("|") : ""

    function chainById(id) {
        for (let i = 0; i < chains.length; ++i)
            if (chains[i].chainId === id) return chains[i]
        return null
    }
    // The row the whole form below edits. Null before the first read, and after a chain has
    // been removed — every control checks it rather than reading through a null.
    readonly property var chain: chainById(selectedChainId)
    readonly property int chainIndex: {
        for (let i = 0; i < chains.length; ++i)
            if (chains[i].chainId === selectedChainId) return i
        return 0
    }

    function chainRowLabel(c) {
        return c.name + " · " + c.chainId + (c.configured ? "" : " · not configured")
    }

    function scopeIndex(scope) {
        if (scope === "testnets") return 1
        if (scope === "both") return 2
        return 0
    }

    // The form holds the user's edits, so it is filled imperatively when the chain changes
    // rather than bound: a binding on `text` is destroyed by the first keystroke, and would
    // then never follow a chain switch.
    function loadForm() {
        endpointField.text = chain ? chain.endpoint : ""
        nameField.text = chain && chain.name !== undefined ? chain.name : ""
        symbolField.text = chain && chain.nativeSymbol !== undefined ? chain.nativeSymbol : ""
        decimalsField.value = chain && chain.nativeDecimals !== undefined
            ? chain.nativeDecimals : 18
        networkKindPicker.currentIndex = !chain || chain.testnet === undefined
            ? 0 : chain.testnet === true ? 2 : 1
        timeoutField.value = chain ? chain.timeoutSecs : 8
        verifiedTimeoutField.value = chain ? chain.verifiedTimeoutSecs : 15
        root.addChainError = ""
    }
    onChainChanged: loadForm()

    function loadBeaconForm() {
        beaconProxyField.text = beaconLoaded && beacon.proxy !== undefined ? beacon.proxy : ""
        beaconProxyRequiredSwitch.checked = beaconLoaded && beacon.proxyRequired === true
        beaconTimeoutField.value = beaconLoaded && beacon.timeoutSecs !== undefined
            ? beacon.timeoutSecs : 15
    }
    onBeaconTransportKeyChanged: loadBeaconForm()
    onSelectedChainIdChanged: {
        beaconEndpointField.text = ""
        beaconIdField.text = ""
        root.beaconAddPending = ""
    }
    onBeaconProvidersChanged: {
        if (root.beaconAddPending.length === 0) return
        for (let i = 0; i < beaconProviders.length; ++i) {
            if (beaconProviders[i].endpoint !== root.beaconAddPending) continue
            beaconEndpointField.text = ""
            beaconIdField.text = ""
            root.beaconAddPending = ""
            return
        }
    }

    // A provider's record since beacon_api last started; it keeps none across restarts.
    function beaconHealthText(h) {
        if (h === undefined || h === null) return ""
        if (h.served === 0 && h.failures === 0) return "No requests yet since beacon_api started."
        let s = "Served " + h.served + " · failed " + h.failures
        if (h.served > 0) s += " · last latency " + h.lastLatencyMs + " ms"
        return s
    }

    // What the last provider_health check found. `ok` only says the check ran.
    function beaconProbeText(p) {
        if (p.pending === true) return "Testing…"
        if (p.ok === undefined) return ""
        if (p.ok !== true) return "Test failed: " + (p.error || "")
        // Unreachable and "answers, but not the light-client API" both land here.
        if (p.servesLightClient !== true)
            return "No light-client update from this provider: " + (p.error || "")
        const behind = p.lagSlots === undefined || p.lagSlots === null
            ? "" : ", " + p.lagSlots + " slots behind the clock"
        if (p.healthy !== true)
            return "Serves the light-client API, but is stale: " + (p.error || "") + "."
        return "Serves the light-client API: slot " + p.slot + behind
             + " (" + p.latencyMs + " ms)."
    }
    function beaconProbeColor(p) {
        if (p.pending === true) return Theme.palette.textSecondary
        if (p.ok === true && p.healthy === true) return Theme.palette.success
        if (p.ok === true && p.servesLightClient === true) return Theme.palette.warning
        return Theme.palette.error
    }

    // The closed set of actions eth_rpc's verdict may carry. Still the authoritative text:
    // `operateVerifiedRoutingButton` below raises an intent for the three actions that name
    // something to go and do, but nothing guarantees a provider exists, so the words stay.
    function actionHint(a) {
        if (a === "wait") return "Waiting for the verified proxy to catch up."
        if (a === "install_or_load") return "Install and start the Verified Proxy module, then reopen this app."
        if (a === "open_verified_proxy") return "Open Verified Proxy and press Start."
        if (a === "restart_or_reload") return "Open Verified Proxy, press Stop then Start. If that does not help, reload the app."
        return ""
    }

    // An empty verdict is "we are reading it", which is neither good news nor bad. Only a
    // verdict that says `usable` may be badged green.
    function verdictText(v) {
        if (v.mode === undefined) return "Reading…"
        if (v.mode === "off") return "Verification off"
        if (v.usable === true) return "Verified routing ready"
        return "Verified routing unavailable"
    }
    function verdictColor(v) {
        if (v.mode === undefined || v.mode === "off") return Theme.palette.textTertiary
        if (v.usable === true) return Theme.palette.success
        if (v.state === "syncing") return Theme.palette.warning
        return Theme.palette.error
    }

    // What the last eth_chainId round-trip proved. A reply from the WRONG chain is the
    // finding worth having: such an endpoint answers every later call confidently and wrongly.
    function probeText(p) {
        if (p.ok === undefined) return ""
        if (p.ok !== true) return "Test failed: " + (p.error || "")
        if (p.reportedChainId !== p.chainId)
            return "This endpoint answered for chain " + p.reportedChainId + ", not "
                 + p.chainId + ". It is an endpoint for a different network."
        return "Answered for chain " + p.reportedChainId + " (route: " + (p.route || "direct") + ")."
    }
    function probeColor(p) {
        if (p.ok === true && p.reportedChainId === p.chainId) return Theme.palette.success
        return Theme.palette.error
    }

    // The routing switch's label is its own text, so it wraps on any design system; a press
    // on it toggles the switch, as the switch's own label did.
    function setVerifiedRouting(on) {
        root.backend.setVerifiedProxyMode(root.selectedChainId, on ? "required" : "off")
    }

    // Assigned from the store, never bound: choosing a scope writes currentIndex internally,
    // which would destroy a binding.
    Binding {
        target: scopePicker
        property: "currentIndex"
        value: root.scopeIndex(root.networkScope)
        restoreMode: Binding.RestoreNone
    }

    // One column that scrolls, the whole page: on a short window the chain's settings are
    // below the networks, not in a pane squeezed under them.
    LogosScrollView {
        id: page
        objectName: "ethRpcPage"
        anchors.fill: parent

        Item {
            width: page.availableWidth
            implicitHeight: column.implicitHeight + 2 * Theme.spacing.medium

            ColumnLayout {
                id: column
                x: Theme.pageMargin(root.width)
                y: Theme.spacing.medium
                width: parent.width - 2 * x
                spacing: Theme.spacing.small

                // The verdict goes under the title when there is no room beside it.
                LogosItemLayout {
                    objectName: "headerLine"
                    Layout.fillWidth: true
                    spacing: Theme.spacing.small

                    LogosText {
                        text: "Ethereum RPC"
                        color: Theme.palette.text
                        wrapMode: Text.Wrap
                        font.pixelSize: Theme.typography.primaryText
                        font.weight: Theme.typography.weightBold
                    }
                    meta: LogosBadge {
                        objectName: "verdictBadge"
                        text: root.verdictText(root.verdict)
                        color: root.verdictColor(root.verdict)
                    }
                    trailing: LogosButton {
                        objectName: "refreshButton"
                        text: "Refresh"
                        enabled: root.ready && !root.backend.busy
                        onClicked: root.backend.refresh()
                    }
                }

                LogosText {
                    objectName: "deviceWideNote"
                    Layout.fillWidth: true
                    wrapMode: Text.WordWrap
                    color: Theme.palette.textSecondary
                    font.pixelSize: Theme.typography.secondaryText
                    text: "These endpoints are stored once for this device and are used by every "
                        + "Logos wallet on it. Changing one here changes it for all of them."
                }

                LogosFrame {
                    objectName: "networksSection"
                    Layout.fillWidth: true
                    contentItem: ColumnLayout {
                        spacing: Theme.spacing.small

                        LogosItemLayout {
                            Layout.fillWidth: true
                            spacing: Theme.spacing.small
                            LogosText {
                                text: "Enabled networks"
                                color: Theme.palette.text
                                wrapMode: Text.Wrap
                                font.weight: Theme.typography.weightBold
                            }
                            meta: [
                                LogosText { text: "Scope"; color: Theme.palette.textSecondary },
                                LogosComboBox {
                                    id: scopePicker
                                    objectName: "networkScopePicker"
                                    model: ["Mainnets", "Testnets", "Both"]
                                    onActivated: if (root.ready)
                                        root.backend.changeNetworkScope(
                                            currentIndex === 1 ? "testnets" : currentIndex === 2 ? "both" : "mainnets")
                                }
                            ]
                        }

                        LogosText { text: "Mainnets"; color: Theme.palette.textSecondary }
                        Repeater {
                            model: root.mainnetChains
                            delegate: chainRow
                        }

                        LogosText { text: "Testnets"; color: Theme.palette.textSecondary }
                        Repeater {
                            model: root.testnetChains
                            delegate: chainRow
                        }

                        LogosText {
                            visible: root.unknownChains.length > 0
                            text: "Unknown network kind"
                            color: Theme.palette.warning
                        }
                        Repeater {
                            model: root.unknownChains
                            delegate: chainRow
                        }
                    }
                }

                LogosText {
                    objectName: "errorLabel"
                    Layout.fillWidth: true
                    visible: root.ready && root.backend.lastError.length > 0
                    // Backend-authored; may contain anything.
                    textFormat: Text.PlainText
                    wrapMode: Text.WordWrap
                    color: Theme.palette.error
                    text: root.ready ? root.backend.lastError : ""
                }

                // ── which chain ───────────────────────────────────────────────────────
                // "Add chain by id" goes under the picker when there is no room beside it.
                LogosItemLayout {
                    objectName: "chainLine"
                    Layout.fillWidth: true
                    spacing: Theme.spacing.small

                    // The picker at most its desktop width; the room left stays empty, so
                    // "Add chain by id" sits at the end.
                    RowLayout {
                        spacing: 0
                        LogosComboBox {
                            id: chainPicker
                            objectName: "chainPicker"
                            Layout.fillWidth: true
                            Layout.preferredWidth: 280
                            Layout.maximumWidth: 280
                            model: root.chains.map(function (c) { return root.chainRowLabel(c) })
                            enabled: root.ready && root.chains.length > 0
                            // Assigned, never bound: selecting a row writes currentIndex internally,
                            // which destroys a declarative binding and leaves the picker free to
                            // drift from the chain the form is actually editing.
                            onModelChanged: currentIndex = root.chainIndex
                            onActivated: if (root.ready) root.backend.selectChain(root.chains[currentIndex].chainId)
                        }
                        Item { Layout.fillWidth: true }
                    }
                    meta: [
                        LogosTextField {
                            id: addChainField
                            objectName: "addChainField"
                            Layout.preferredWidth: 160
                            Layout.fillWidth: true
                            placeholderText: "Add chain by id"
                        },
                        LogosButton {
                            objectName: "addChainButton"
                            text: "Add"
                            enabled: root.ready
                            // The .rep carries chain ids as int, so this app cannot address one
                            // past 2^31 — said out loud rather than silently wrapping the number.
                            onClicked: {
                                var t = addChainField.text.trim()
                                var n = parseInt(t, 10)
                                if (!/^[0-9]+$/.test(t) || !(n > 0) || n > 2147483647) {
                                    root.addChainError = "Enter a chain id: a whole number from 1 to 2147483647."
                                    return
                                }
                                addChainField.text = ""
                                root.backend.selectChain(n)
                            }
                        }
                    ]
                }

                LogosText {
                    objectName: "addChainError"
                    Layout.fillWidth: true
                    visible: root.addChainError.length > 0
                    wrapMode: Text.WordWrap
                    color: Theme.palette.error
                    text: root.addChainError
                }

                // ── the selected chain ────────────────────────────────────────────────
                LogosText {
                    objectName: "noChainsNote"
                    Layout.fillWidth: true
                    visible: root.ready && root.chain === null
                    wrapMode: Text.WordWrap
                    color: Theme.palette.textSecondary
                    text: "No chain selected. Pick one above, or add one by its chain id."
                }

                ColumnLayout {
                    objectName: "chainSection"
                    Layout.fillWidth: true
                    visible: root.chain !== null
                    spacing: Theme.spacing.small

                    // The kind stays beside the name; the note goes under them when there is
                    // no room beside them.
                    LogosItemLayout {
                        objectName: "chainTitleLine"
                        Layout.fillWidth: true
                        spacing: Theme.spacing.small
                        minimumContentWidth: Math.min(chainTitleRow.implicitWidth, width)

                        RowLayout {
                            id: chainTitleRow
                            spacing: 0
                            LogosText {
                                objectName: "chainTitle"
                                Layout.fillWidth: true
                                // Rounded up: the layout rounds a width down, and the name
                                // would wrap a few pixels short of its own width.
                                Layout.maximumWidth: Math.ceil(implicitWidth)
                                text: root.chain ? root.chain.name : ""
                                textFormat: Text.PlainText
                                wrapMode: Text.WrapAtWordBoundaryOrAnywhere
                                color: Theme.palette.text
                                font.weight: Theme.typography.weightBold
                            }
                            LogosBadge {
                                objectName: "chainKindBadge"
                                Layout.leftMargin: Theme.spacing.small
                                // Absent, not false: the backend names no `testnet` for a chain id
                                // it has no name for, and "unknown" is the only honest badge for one.
                                text: root.chain === null ? ""
                                    : root.chain.testnet === true ? "TESTNET"
                                    : root.chain.testnet === false ? "MAINNET" : "UNKNOWN NETWORK"
                                color: root.chain === null ? Theme.palette.textTertiary
                                     : root.chain.testnet === true ? Theme.palette.accentOrange
                                     : root.chain.testnet === false ? Theme.palette.success
                                                                    : Theme.palette.warning
                            }
                            Item { Layout.fillWidth: true }
                        }
                        meta: LogosText {
                            objectName: "configuredNote"
                            Layout.fillWidth: true
                            wrapMode: Text.WordWrap
                            color: Theme.palette.textSecondary
                            font.pixelSize: Theme.typography.secondaryText
                            text: root.chain && root.chain.configured
                                  ? "Configured" : "Not configured yet — the values below are defaults."
                        }
                    }

                    LogosFrame {
                        objectName: "metadataSection"
                        Layout.fillWidth: true
                        contentItem: ColumnLayout {
                            spacing: Theme.spacing.small
                            LogosText { text: "Network metadata"; color: Theme.palette.textSecondary }
                            // The symbol, decimals, kind and Save go under the name when there is
                            // no room beside it.
                            LogosItemLayout {
                                Layout.fillWidth: true
                                spacing: Theme.spacing.small
                                LogosTextField {
                                    id: nameField
                                    objectName: "networkNameField"
                                    placeholderText: "Network name"
                                }
                                meta: [
                                    LogosTextField {
                                        id: symbolField
                                        objectName: "nativeSymbolField"
                                        Layout.preferredWidth: 130
                                        placeholderText: "Symbol"
                                    },
                                    LogosSpinBox {
                                        id: decimalsField
                                        objectName: "nativeDecimalsField"
                                        from: 0
                                        to: 255
                                        value: 18
                                    },
                                    LogosComboBox {
                                        id: networkKindPicker
                                        objectName: "networkKindPicker"
                                        model: ["Unknown", "Mainnet", "Testnet"]
                                    },
                                    LogosButton {
                                        objectName: "saveMetadataButton"
                                        text: "Save metadata"
                                        enabled: root.ready && root.chain && root.chain.configured
                                        onClicked: root.backend.setMetadata(
                                            root.selectedChainId, nameField.text, symbolField.text,
                                            decimalsField.value,
                                            networkKindPicker.currentIndex === 0
                                                ? -1 : networkKindPicker.currentIndex === 2 ? 1 : 0)
                                    }
                                ]
                            }
                        }
                    }

                    // ── endpoint ──────────────────────────────────────────────────────
                    LogosFrame {
                        objectName: "endpointSection"
                        Layout.fillWidth: true
                        contentItem: ColumnLayout {
                            spacing: Theme.spacing.small

                            LogosText { text: "JSON-RPC endpoint"; color: Theme.palette.textSecondary }

                            LogosTextField {
                                id: endpointField
                                objectName: "endpointField"
                                Layout.fillWidth: true
                                placeholderText: "https://…"
                            }

                            LogosText {
                                objectName: "endpointSchemeWarning"
                                Layout.fillWidth: true
                                visible: endpointField.text.trim().length > 0
                                         && endpointField.text.trim().indexOf("https://") !== 0
                                wrapMode: Text.WordWrap
                                color: Theme.palette.warning
                                font.pixelSize: Theme.typography.secondaryText
                                text: "This is not an https endpoint, so every request — including "
                                    + "the addresses being asked about — travels in the clear."
                            }

                            LogosButtonRow {
                                objectName: "endpointButtons"
                                Layout.fillWidth: true
                                stackOnPhone: false
                                alignment: Qt.AlignLeft
                                leftActions: [
                                    LogosButton {
                                        objectName: "saveEndpointButton"
                                        text: "Save endpoint"
                                        enabled: root.ready && !root.backend.busy
                                        // Saves ONLY the endpoint: the store is shared, so retyping
                                        // a URL must not reset another wallet's mode or timeouts.
                                        onClicked: root.backend.setEndpoint(root.selectedChainId,
                                                                            endpointField.text)
                                    },
                                    LogosButton {
                                        objectName: "testEndpointButton"
                                        text: "Test"
                                        enabled: root.ready && root.chain && root.chain.configured
                                        onClicked: root.backend.testEndpoint(root.selectedChainId)
                                    }
                                ]
                            }
                            LogosText {
                                objectName: "testHint"
                                Layout.fillWidth: true
                                visible: root.chain !== null && !root.chain.configured
                                wrapMode: Text.WordWrap
                                color: Theme.palette.textSecondary
                                font.pixelSize: Theme.typography.secondaryText
                                text: "Save an endpoint before testing it."
                            }

                            LogosText {
                                objectName: "probeResult"
                                Layout.fillWidth: true
                                visible: text.length > 0
                                // Carries eth_rpc's own transport error.
                                textFormat: Text.PlainText
                                wrapMode: Text.WordWrap
                                color: root.probeColor(root.probe)
                                text: root.probeText(root.probe)
                            }
                        }
                    }

                    // ── verified routing ──────────────────────────────────────────────
                    LogosFrame {
                        objectName: "verifiedSection"
                        Layout.fillWidth: true
                        contentItem: ColumnLayout {
                            spacing: Theme.spacing.small

                            // The label sits where the switch's own would: after the switch's
                            // spacing, with no padding or layout gap between.
                            LogosItemLayout {
                                objectName: "verifiedProxyLine"
                                Layout.fillWidth: true
                                spacing: 0
                                leading: LogosSwitch {
                                    id: verifiedSwitch
                                    objectName: "verifiedProxySwitch"
                                    rightPadding: 0
                                    Accessible.name: verifiedLabel.text
                                    enabled: root.ready && root.chain !== null && root.chain.configured
                                    onToggled: root.setVerifiedRouting(checked)
                                    // A refused change must snap the switch back. Toggling writes
                                    // `checked` internally, which destroys a plain binding — leaving
                                    // the switch showing a setting eth_rpc never accepted.
                                    Binding on checked {
                                        value: root.chain !== null && root.chain.verifiedProxyMode === "required"
                                        restoreMode: Binding.RestoreNone
                                    }
                                }
                                // The label its own width, so a press on the empty line past it
                                // toggles nothing.
                                RowLayout {
                                    spacing: 0
                                    LogosText {
                                        id: verifiedLabel
                                        objectName: "verifiedProxyLabel"
                                        Layout.fillWidth: true
                                        // Rounded up: the layout rounds a width down.
                                        Layout.maximumWidth: Math.ceil(implicitWidth)
                                        wrapMode: Text.WordWrap
                                        color: verifiedSwitch.enabled ? Theme.palette.text : Theme.palette.textMuted
                                        opacity: verifiedSwitch.opacity
                                        text: "Route through the light-client verified proxy"
                                        TapHandler {
                                            enabled: verifiedSwitch.enabled
                                            onTapped: root.setVerifiedRouting(!verifiedSwitch.checked)
                                        }
                                    }
                                    Item { Layout.fillWidth: true }
                                }
                            }

                            LogosText {
                                Layout.fillWidth: true
                                wrapMode: Text.WordWrap
                                color: Theme.palette.textSecondary
                                font.pixelSize: Theme.typography.secondaryText
                                text: "There is no \"preferred\" setting. Verified routing either "
                                    + "proves an answer or refuses it — answering from an unverified "
                                    + "source when verification was asked for is the failure this "
                                    + "prevents."
                            }

                            LogosText {
                                objectName: "verifiedNotConfigured"
                                Layout.fillWidth: true
                                visible: root.chain !== null && !root.chain.configured
                                wrapMode: Text.WordWrap
                                color: Theme.palette.textSecondary
                                font.pixelSize: Theme.typography.secondaryText
                                text: "Save an endpoint first: verified routing is stored against a "
                                    + "chain's configuration, and there is none yet."
                            }

                            LogosText {
                                objectName: "verdictMessage"
                                Layout.fillWidth: true
                                visible: text.length > 0
                                // eth_rpc's own words.
                                textFormat: Text.PlainText
                                wrapMode: Text.WordWrap
                                color: root.verdictColor(root.verdict)
                                text: root.verdict.message !== undefined ? root.verdict.message : ""
                            }
                            LogosText {
                                objectName: "verdictAction"
                                Layout.fillWidth: true
                                visible: text.length > 0
                                textFormat: Text.PlainText
                                wrapMode: Text.WordWrap
                                color: Theme.palette.textSecondary
                                text: root.actionHint(root.verdict.action)
                            }
                            LogosButton {
                                objectName: "operateVerifiedRoutingButton"
                                // `wait` is the one action with nothing to go and do — the proxy
                                // is already running and catching up.
                                visible: root.verdict.action !== undefined
                                         && root.verdict.action.length > 0
                                         && root.verdict.action !== "wait"
                                text: "Open Verified Proxy"
                                onClicked: root.operateVerifiedRouting()
                            }
                            LogosText {
                                objectName: "routingNote"
                                Layout.fillWidth: true
                                visible: root.routingNote.length > 0
                                textFormat: Text.PlainText
                                wrapMode: Text.WordWrap
                                color: Theme.palette.textSecondary
                                text: root.routingNote
                            }
                            LogosText {
                                objectName: "verdictDetail"
                                Layout.fillWidth: true
                                visible: root.verdict.detail !== undefined && root.verdict.detail.length > 0
                                textFormat: Text.PlainText
                                wrapMode: Text.WordWrap
                                color: Theme.palette.textTertiary
                                font.pixelSize: Theme.typography.secondaryText
                                text: root.verdict.detail !== undefined ? root.verdict.detail : ""
                            }

                            // Moved here from the wallet's Settings sheet, which no longer
                            // configures any of this.
                            LogosText {
                                objectName: "verifiedTestnetWarning"
                                Layout.fillWidth: true
                                visible: root.chain !== null && root.chain.testnet === true
                                wrapMode: Text.WordWrap
                                color: Theme.palette.warning
                                font.pixelSize: Theme.typography.secondaryText
                                text: "Verified mode needs an archive endpoint that serves "
                                    + "eth_getProof for finalized blocks. No free Sepolia endpoint "
                                    + "does, so balances will fail. Set your own archive endpoint "
                                    + "above, or use verified mode on mainnet."
                            }
                        }
                    }

                    // ── beacon (consensus-layer) providers ────────────────────────────
                    LogosFrame {
                        objectName: "beaconSection"
                        Layout.fillWidth: true
                        contentItem: ColumnLayout {
                            spacing: Theme.spacing.small

                            LogosText {
                                Layout.fillWidth: true
                                wrapMode: Text.WordWrap
                                text: "Beacon (consensus-layer) providers"
                                color: Theme.palette.textSecondary
                            }

                            LogosText {
                                Layout.fillWidth: true
                                wrapMode: Text.WordWrap
                                color: Theme.palette.textSecondary
                                font.pixelSize: Theme.typography.secondaryText
                                text: "The Beacon API providers the light client follows this chain "
                                    + "through. Like the endpoints, they are stored once for this "
                                    + "device, by beacon_api_module."
                            }

                            LogosText {
                                objectName: "beaconTrustNote"
                                Layout.fillWidth: true
                                wrapMode: Text.WordWrap
                                color: Theme.palette.textSecondary
                                font.pixelSize: Theme.typography.secondaryText
                                text: "Plain http is acceptable here, unlike for the JSON-RPC endpoint: "
                                    + "the light client checks the sync-committee signatures on what "
                                    + "these providers send, so a provider can withhold data but "
                                    + "cannot forge it."
                            }

                            LogosText {
                                objectName: "beaconNotConfigured"
                                Layout.fillWidth: true
                                visible: root.chain !== null && !root.chain.configured
                                wrapMode: Text.WordWrap
                                color: Theme.palette.textSecondary
                                font.pixelSize: Theme.typography.secondaryText
                                text: "Save an endpoint first: this app edits beacon providers only "
                                    + "for a chain it has a configuration for."
                            }

                            LogosText {
                                objectName: "beaconReadError"
                                Layout.fillWidth: true
                                visible: root.beaconLoaded && root.beacon.error !== undefined
                                // beacon_api's own words.
                                textFormat: Text.PlainText
                                wrapMode: Text.WordWrap
                                color: Theme.palette.error
                                text: "The beacon providers could not be read: "
                                    + (root.beacon.error !== undefined ? root.beacon.error : "")
                            }

                            LogosText {
                                objectName: "beaconEmptyNote"
                                Layout.fillWidth: true
                                visible: root.beaconLoaded && root.beacon.error === undefined
                                         && root.beaconProviders.length === 0
                                wrapMode: Text.WordWrap
                                color: Theme.palette.textSecondary
                                text: "No beacon providers for this chain."
                            }

                            Repeater {
                                model: root.beaconProviders
                                delegate: ColumnLayout {
                                    required property var modelData
                                    Layout.fillWidth: true
                                    spacing: Theme.spacing.tiny

                                    // The badges, switch and buttons go under the provider when
                                    // there is no room beside it.
                                    LogosItemLayout {
                                        Layout.fillWidth: true
                                        spacing: Theme.spacing.small
                                        // Its parts stay beside the endpoint while it keeps half
                                        // the line, or all it needs.
                                        minimumContentWidth: Math.min(providerLabel.implicitWidth, width / 2)
                                        LogosText {
                                            id: providerLabel
                                            objectName: "beaconProviderLabel_" + modelData.id
                                            // Wrapped, not elided: the endpoint is what the row is.
                                            wrapMode: Text.WrapAtWordBoundaryOrAnywhere
                                            textFormat: Text.PlainText
                                            color: modelData.enabled === true
                                                   ? Theme.palette.text : Theme.palette.textTertiary
                                            text: modelData.id + " · " + modelData.endpoint
                                        }
                                        meta: [
                                            LogosBadge {
                                                visible: modelData.https !== true
                                                text: "HTTP"
                                                color: Theme.palette.textTertiary
                                            },
                                            LogosBadge {
                                                visible: modelData.source === "default"
                                                text: "BUILT-IN"
                                                color: Theme.palette.textTertiary
                                            },
                                            LogosSwitch {
                                                objectName: "beaconProviderEnabled_" + modelData.id
                                                text: "Enabled"
                                                enabled: root.beaconEditable
                                                onToggled: root.backend.setBeaconProviderEnabled(
                                                               root.selectedChainId, modelData.id, checked)
                                                // A refused toggle must snap back, as the routing
                                                // switch does.
                                                Binding on checked {
                                                    value: modelData.enabled === true
                                                    restoreMode: Binding.RestoreNone
                                                }
                                            },
                                            LogosButton {
                                                objectName: "beaconProviderTest_" + modelData.id
                                                text: "Test"
                                                enabled: root.ready
                                                onClicked: root.backend.testBeaconProvider(
                                                               root.selectedChainId, modelData.id)
                                            },
                                            LogosButton {
                                                objectName: "beaconProviderRemove_" + modelData.id
                                                text: "Remove"
                                                enabled: root.beaconEditable
                                                onClicked: {
                                                    root.beaconRemoveId = modelData.id
                                                    removeBeaconProviderDialog.open()
                                                }
                                            }
                                        ]
                                    }

                                    LogosText {
                                        objectName: "beaconProviderHealth_" + modelData.id
                                        Layout.fillWidth: true
                                        visible: text.length > 0
                                        wrapMode: Text.WordWrap
                                        color: Theme.palette.textTertiary
                                        font.pixelSize: Theme.typography.secondaryText
                                        text: root.beaconHealthText(modelData.health)
                                    }
                                    LogosText {
                                        objectName: "beaconProviderLastError_" + modelData.id
                                        Layout.fillWidth: true
                                        visible: modelData.health !== undefined
                                                 && modelData.health.lastError.length > 0
                                        // A transport error from beacon_api; may contain anything.
                                        textFormat: Text.PlainText
                                        wrapMode: Text.WrapAtWordBoundaryOrAnywhere
                                        // Kept after a later success, so red only while failing.
                                        color: modelData.health !== undefined
                                               && modelData.health.consecutiveFailures > 0
                                               ? Theme.palette.error : Theme.palette.textTertiary
                                        font.pixelSize: Theme.typography.secondaryText
                                        text: modelData.health !== undefined
                                              ? "Last error: " + modelData.health.lastError : ""
                                    }
                                    LogosText {
                                        objectName: "beaconProviderProbe_" + modelData.id
                                        Layout.fillWidth: true
                                        visible: root.beaconProbe.chainId === root.selectedChainId
                                                 && root.beaconProbe.provider === modelData.id
                                                 && text.length > 0
                                        textFormat: Text.PlainText
                                        wrapMode: Text.WrapAtWordBoundaryOrAnywhere
                                        color: root.beaconProbeColor(root.beaconProbe)
                                        text: root.beaconProbeText(root.beaconProbe)
                                    }
                                }
                            }

                            LogosText {
                                objectName: "beaconNoneEnabled"
                                Layout.fillWidth: true
                                visible: root.beaconLoaded && root.beacon.error === undefined
                                         && root.beaconEnabledCount === 0
                                wrapMode: Text.WordWrap
                                color: Theme.palette.warning
                                font.pixelSize: Theme.typography.secondaryText
                                text: "No provider is enabled, so the verified proxy cannot start on "
                                    + "this chain."
                            }

                            // The id and Add go under the endpoint when there is no room beside it.
                            LogosItemLayout {
                                Layout.fillWidth: true
                                spacing: Theme.spacing.small
                                LogosTextField {
                                    id: beaconEndpointField
                                    objectName: "beaconEndpointField"
                                    placeholderText: "Beacon API endpoint, https://… or http://…"
                                }
                                meta: [
                                    LogosTextField {
                                        id: beaconIdField
                                        objectName: "beaconIdField"
                                        Layout.preferredWidth: 160
                                        Layout.fillWidth: true
                                        placeholderText: "Id (optional)"
                                    },
                                    LogosButton {
                                        objectName: "addBeaconProviderButton"
                                        text: "Add provider"
                                        enabled: root.beaconEditable
                                        onClicked: {
                                            // beacon_api stores it trimmed, without trailing slashes.
                                            root.beaconAddPending =
                                                beaconEndpointField.text.trim().replace(/\/+$/, "")
                                            root.backend.addBeaconProvider(root.selectedChainId,
                                                                           beaconEndpointField.text,
                                                                           beaconIdField.text)
                                        }
                                    }
                                ]
                            }

                            // ── beacon_api's transport ────────────────────────────────────
                            LogosText {
                                text: "Beacon transport"
                                color: Theme.palette.textSecondary
                            }
                            // The switch goes under the proxy when there is no room beside it.
                            LogosItemLayout {
                                Layout.fillWidth: true
                                spacing: Theme.spacing.small
                                LogosTextField {
                                    id: beaconProxyField
                                    objectName: "beaconProxyField"
                                    placeholderText: "Proxy, e.g. socks5h://127.0.0.1:9050 (empty: none)"
                                }
                                meta: LogosSwitch {
                                    id: beaconProxyRequiredSwitch
                                    objectName: "beaconProxyRequiredSwitch"
                                    text: "Require a proxy"
                                }
                            }
                            // Save goes to the next line when there is no room beside the timeout.
                            Flow {
                                objectName: "beaconTimeoutLine"
                                Layout.fillWidth: true
                                spacing: Theme.spacing.small
                                RowLayout {
                                    // Its label wraps rather than pass the frame's edge.
                                    width: Math.min(implicitWidth, parent.width)
                                    spacing: Theme.spacing.small
                                    LogosText {
                                        Layout.fillWidth: true
                                        wrapMode: Text.WordWrap
                                        text: "Timeout (seconds)"
                                        color: Theme.palette.textSecondary
                                    }
                                    LogosSpinBox {
                                        id: beaconTimeoutField
                                        objectName: "beaconTimeoutField"
                                        from: 1
                                        to: 120
                                        value: 15
                                    }
                                }
                                LogosButton {
                                    objectName: "saveBeaconTransportButton"
                                    text: "Save beacon transport"
                                    enabled: root.beaconEditable
                                    onClicked: root.backend.setBeaconTransport(
                                        root.selectedChainId, beaconProxyField.text,
                                        beaconProxyRequiredSwitch.checked, beaconTimeoutField.value)
                                }
                            }

                            LogosText {
                                objectName: "beaconProxyRequiredNote"
                                Layout.fillWidth: true
                                wrapMode: Text.WordWrap
                                color: Theme.palette.textSecondary
                                font.pixelSize: Theme.typography.secondaryText
                                text: "With \"Require a proxy\" on, beacon_api refuses to send a "
                                    + "request in the clear when no proxy is set."
                            }

                            LogosText {
                                objectName: "beaconVerifiedProxyNote"
                                Layout.fillWidth: true
                                wrapMode: Text.WordWrap
                                color: Theme.palette.textSecondary
                                font.pixelSize: Theme.typography.secondaryText
                                text: "The verified proxy reads the enabled providers' URLs when it "
                                    + "starts and fetches from them itself. So a change here applies "
                                    + "the next time it starts, beacon_api's failover and these proxy "
                                    + "settings do not apply to it, and it refuses to start on a "
                                    + "chain set to go through a proxy."
                            }

                            LogosText {
                                objectName: "beaconProxiedWarning"
                                Layout.fillWidth: true
                                visible: root.beaconProxied
                                wrapMode: Text.WordWrap
                                color: Theme.palette.warning
                                font.pixelSize: Theme.typography.secondaryText
                                text: "This chain is set to go through a proxy, so the verified proxy "
                                    + "will refuse to start on it."
                            }
                        }
                    }

                    // ── transport timeouts ────────────────────────────────────────────
                    LogosFrame {
                        objectName: "timeoutsSection"
                        Layout.fillWidth: true
                        contentItem: ColumnLayout {
                            spacing: Theme.spacing.small

                            LogosText { text: "Timeouts (seconds)"; color: Theme.palette.textSecondary }

                            // Each timeout and Save go to the next line when they don't fit.
                            Flow {
                                objectName: "timeoutsLine"
                                Layout.fillWidth: true
                                spacing: Theme.spacing.small
                                RowLayout {
                                    width: Math.min(implicitWidth, parent.width)
                                    spacing: Theme.spacing.small
                                    LogosText {
                                        Layout.fillWidth: true
                                        wrapMode: Text.WordWrap
                                        text: "Endpoint"
                                        color: Theme.palette.textSecondary
                                    }
                                    LogosSpinBox {
                                        id: timeoutField
                                        objectName: "timeoutField"
                                        from: 1
                                        to: 60
                                    }
                                }
                                RowLayout {
                                    width: Math.min(implicitWidth, parent.width)
                                    spacing: Theme.spacing.small
                                    LogosText {
                                        Layout.fillWidth: true
                                        wrapMode: Text.WordWrap
                                        text: "Verified leg"
                                        color: Theme.palette.textSecondary
                                    }
                                    LogosSpinBox {
                                        id: verifiedTimeoutField
                                        objectName: "verifiedTimeoutField"
                                        from: 1
                                        to: 60
                                    }
                                }
                                LogosButton {
                                    objectName: "saveTimeoutsButton"
                                    text: "Save timeouts"
                                    enabled: root.ready && root.chain && root.chain.configured
                                    onClicked: root.backend.setTimeouts(root.selectedChainId,
                                                                         timeoutField.value,
                                                                         verifiedTimeoutField.value)
                                }
                            }

                            LogosText {
                                Layout.fillWidth: true
                                wrapMode: Text.WordWrap
                                color: Theme.palette.textSecondary
                                font.pixelSize: Theme.typography.secondaryText
                                text: "Above about 20 seconds the Logos call deadline fires first, "
                                    + "so a larger value has no effect. The verified leg is a second "
                                    + "hop and needs the longer of the two."
                            }
                        }
                    }

                    // ── removal ───────────────────────────────────────────────────────
                    LogosButton {
                        objectName: "removeChainButton"
                        Layout.maximumWidth: parent.width
                        text: "Remove this chain's configuration"
                        enabled: root.ready && root.chain && root.chain.configured
                        onClicked: removeChainDialog.open()
                    }
                }
            }
        }
    }

    // A network's row in the list above: its switch goes under the name when there is no
    // room beside it.
    Component {
        id: chainRow
        LogosItemLayout {
            required property var modelData
            Layout.fillWidth: true
            spacing: Theme.spacing.small
            LogosText {
                text: modelData.name + " · " + modelData.chainId
                color: Theme.palette.text
                textFormat: Text.PlainText
                wrapMode: Text.WrapAtWordBoundaryOrAnywhere
            }
            meta: LogosSwitch {
                objectName: "chainEnabled_" + modelData.chainId
                text: modelData.inScope === true ? "Enabled · in scope" : "Enabled"
                onToggled: root.backend.setChainEnabled(modelData.chainId, checked)
                Binding on checked {
                    value: modelData.enabled === true
                    restoreMode: Binding.RestoreNone
                }
            }
        }
    }

    // Centred on the page at its preferred width; a sheet across the bottom of a phone-wide one.
    LogosWarningDialog {
        id: removeChainDialog
        objectName: "removeChainDialog"
        preferredWidth: 460
        accentColor: Theme.palette.error
        title: "Remove this chain's configuration?"
        message: "Every Logos wallet on this device loses this endpoint and its verified-routing "
               + "setting, not just this app. Nothing is deleted on the chain itself."

        leftActions: [
            LogosButton {
                objectName: "removeChainCancel"
                text: "Cancel"
                onClicked: removeChainDialog.close()
            }
        ]
        rightActions: [
            LogosButton {
                objectName: "removeChainConfirm"
                text: "Remove"
                onClicked: {
                    root.backend.removeChain(root.selectedChainId)
                    removeChainDialog.close()
                }
            }
        ]
    }

    LogosWarningDialog {
        id: removeBeaconProviderDialog
        objectName: "removeBeaconProviderDialog"
        preferredWidth: 460
        accentColor: Theme.palette.error
        title: "Remove this beacon provider?"
        message: "\"" + root.beaconRemoveId + "\" goes for every app on this device, not just "
               + "this one. A built-in provider removed here is not added back later; disable "
               + "it instead to keep it."

        leftActions: [
            LogosButton {
                objectName: "removeBeaconProviderCancel"
                text: "Cancel"
                onClicked: removeBeaconProviderDialog.close()
            }
        ]
        rightActions: [
            LogosButton {
                objectName: "removeBeaconProviderConfirm"
                text: "Remove"
                onClicked: {
                    root.backend.removeBeaconProvider(root.selectedChainId, root.beaconRemoveId)
                    removeBeaconProviderDialog.close()
                }
            }
        ]
    }
}
