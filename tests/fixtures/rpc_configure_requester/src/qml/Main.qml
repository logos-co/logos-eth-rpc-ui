import QtQuick

// The button asks for evm.rpc.configure on its click. tests/intents.mjs reads
// requester.status, and sets how evm.verified_routing.operate is answered through `backend`.
Rectangle {
    id: root
    objectName: "requester.root"
    color: "white"

    readonly property var backend: logos.module("rpc_configure_requester")
    property bool ready: false

    Connections {
        target: logos
        function onViewModuleReadyChanged(moduleName, isReady) {
            if (moduleName === "rpc_configure_requester") root.ready = isReady && root.backend !== null
        }
    }
    Component.onCompleted: root.ready = root.backend !== null && logos.isViewModuleReady("rpc_configure_requester")

    Column {
        anchors.centerIn: parent
        spacing: 8
        Text { objectName: "requester.status"; text: "Status: " + (root.ready ? root.backend.status : "connecting") }
        Rectangle {
            objectName: "requester.ask"
            width: 200; height: 36
            color: "#ddd"
            Text { anchors.centerIn: parent; text: "Configure RPC" }
            MouseArea { anchors.fill: parent; onClicked: root.backend.ask() }
        }
    }
}
