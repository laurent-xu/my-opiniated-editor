(() => {
  const workspace = document.getElementById("workspace");
  if (!workspace || workspace.dataset.moeClipboardBridge !== "v1") {
    return;
  }

  let port = null;
  let portTrusted = false;
  let reconnectTimer = null;
  let copyHintTimer = null;

  function scheduleCopyHint() {
    if (!portTrusted) {
      return;
    }
    if (copyHintTimer !== null) {
      clearTimeout(copyHintTimer);
    }
    copyHintTimer = setTimeout(() => {
      copyHintTimer = null;
      if (port && portTrusted) {
        port.postMessage({ type: "CLIENT_COPY_HINT" });
      }
    }, 25);
  }

  function notifyBridgeState(type) {
    window.postMessage(
      {
        channel: "moe-clipboard",
        type,
      },
      window.location.origin,
    );
  }

  function connect() {
    if (reconnectTimer !== null) {
      clearTimeout(reconnectTimer);
      reconnectTimer = null;
    }
    portTrusted = false;
    try {
      port = chrome.runtime.connect({ name: "moe-clipboard-tab" });
    } catch (_error) {
      notifyBridgeState("bridgeDisconnected");
      reconnectTimer = setTimeout(connect, 2000);
      return;
    }

    port.onMessage.addListener((message) => {
      if (!message || typeof message.type !== "string") {
        return;
      }
      if (message.type === "TRUST_STATE") {
        portTrusted = Boolean(message.trusted);
        notifyBridgeState(portTrusted ? "bridgeReady" : "bridgeDisconnected");
        return;
      }
      if (!portTrusted || message.type !== "CLIENT_CLIPBOARD_UPDATE") {
        return;
      }
      if (typeof message.text !== "string" || message.text.length === 0) {
        return;
      }
      window.postMessage(
        {
          channel: "moe-clipboard",
          type: "clientUpdate",
          text: message.text,
          hash: message.hash || "",
        },
        window.location.origin,
      );
    });

    port.onDisconnect.addListener(() => {
      port = null;
      portTrusted = false;
      notifyBridgeState("bridgeDisconnected");
      reconnectTimer = setTimeout(connect, 1500);
    });

    port.postMessage({
      type: "TAB_HELLO",
      focused: document.hasFocus(),
    });
  }

  window.addEventListener("message", (event) => {
    if (event.source !== window || event.origin !== window.location.origin) {
      return;
    }
    const data = event.data;
    if (!data || data.channel !== "moe-clipboard") {
      return;
    }
    if (data.type === "bridgePing") {
      notifyBridgeState(port && portTrusted ? "bridgeReady" : "bridgeDisconnected");
      return;
    }
    if (data.type !== "editorUpdate") {
      return;
    }
    if (port && portTrusted && typeof data.text === "string" && data.text.length > 0) {
      port.postMessage({
        type: "EDITOR_CLIPBOARD_UPDATE",
        text: data.text,
        hash: data.hash || "",
        sequence: Number(data.sequence || 0),
        source: data.source || "editor",
      });
    }
  });

  window.addEventListener("focus", () => {
    if (port && portTrusted) {
      port.postMessage({ type: "TAB_FOCUS" });
    }
  });

  document.addEventListener("copy", scheduleCopyHint);
  document.addEventListener("cut", scheduleCopyHint);

  connect();
})();
