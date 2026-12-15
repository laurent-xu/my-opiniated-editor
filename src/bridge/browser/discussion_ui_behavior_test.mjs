import assert from "node:assert/strict";
import { execFileSync } from "node:child_process";
import vm from "node:vm";

const assetDumper = process.argv[2];
assert.ok(assetDumper, "expected path to dump_browser_assets binary");
const wireDumper = process.argv[3] || "";

function dumpAsset(name) {
  return execFileSync(assetDumper, [name], {
    encoding: "utf8",
    maxBuffer: 16 * 1024 * 1024,
  });
}

function dumpWireJson(args) {
  assert.ok(wireDumper, "expected path to dump_discussion_wire_pagination binary");
  const out = execFileSync(wireDumper, args, {
    encoding: "utf8",
    maxBuffer: 16 * 1024 * 1024,
  });
  return JSON.parse(out.trim());
}

const BROWSER_HTML = dumpAsset("html");
const BROWSER_CLIENT_JS = dumpAsset("client_js");
const BROWSER_DISCUSSION_JS = dumpAsset("discussion_js");
const MOBILE_HTML = dumpAsset("mobile_html");
const MOBILE_JS = dumpAsset("mobile_js");

// Minimal deterministic DOM + Event + WebSocket + xterm harness for testing the
// compiled browser assets directly in Node without external npm dependencies.
const VOID_TAGS = new Set([
  "AREA",
  "BASE",
  "BR",
  "COL",
  "EMBED",
  "HR",
  "IMG",
  "INPUT",
  "LINK",
  "META",
  "PARAM",
  "SOURCE",
  "TRACK",
  "WBR",
]);

function decodeEntities(text) {
  return String(text || "")
    .replace(/&amp;/g, "&")
    .replace(/&lt;/g, "<")
    .replace(/&gt;/g, ">")
    .replace(/&quot;/g, '"')
    .replace(/&times;/g, "\u00d7")
    .replace(/&middot;/g, "\u00b7")
    .replace(/&ndash;/g, "\u2013")
    .replace(/&#(\d+);/g, (_, n) => String.fromCodePoint(Number(n)));
}

function camelToKebab(str) {
  return String(str).replace(/[A-Z]/g, (m) => `-${m.toLowerCase()}`);
}

function kebabToCamel(str) {
  return String(str).replace(/-([a-z])/g, (_, c) => c.toUpperCase());
}

class FakeEvent {
  constructor(type, init = {}) {
    this.type = type;
    this.bubbles = init.bubbles !== undefined ? Boolean(init.bubbles) : true;
    this.cancelable = init.cancelable !== undefined ? Boolean(init.cancelable) : true;
    this.defaultPrevented = false;
    this.propagationStopped = false;
    this.immediatePropagationStopped = false;
    this.target = null;
    this.currentTarget = null;
    this.isTrusted = init.isTrusted !== undefined ? Boolean(init.isTrusted) : true;
    for (const [k, v] of Object.entries(init)) {
      if (!(k in this)) {
        this[k] = v;
      }
    }
  }
  preventDefault() {
    this.defaultPrevented = true;
  }
  stopPropagation() {
    this.propagationStopped = true;
  }
  stopImmediatePropagation() {
    this.immediatePropagationStopped = true;
    this.propagationStopped = true;
  }
}

class FakeCustomEvent extends FakeEvent {
  constructor(type, init = {}) {
    super(type, init);
    this.detail = init.detail !== undefined ? init.detail : null;
  }
}

class FakeEventTarget {
  constructor() {
    this._listeners = new Map();
  }
  addEventListener(type, fn, opts = false) {
    if (typeof fn !== "function") {
      return;
    }
    const capture = typeof opts === "boolean" ? opts : Boolean(opts && opts.capture);
    let list = this._listeners.get(type);
    if (!list) {
      list = [];
      this._listeners.set(type, list);
    }
    list.push({ fn, capture });
  }
  removeEventListener(type, fn, opts = false) {
    const capture = typeof opts === "boolean" ? opts : Boolean(opts && opts.capture);
    const list = this._listeners.get(type);
    if (!list) {
      return;
    }
    this._listeners.set(
      type,
      list.filter((entry) => entry.fn !== fn || entry.capture !== capture),
    );
  }
  _invokeListeners(event, capturePhase) {
    const list = this._listeners.get(event.type);
    if (!list || list.length === 0) {
      return;
    }
    for (const entry of list.slice()) {
      if (entry.capture !== capturePhase) {
        continue;
      }
      if (event.immediatePropagationStopped) {
        break;
      }
      event.currentTarget = this;
      entry.fn.call(this, event);
    }
  }
  dispatchEvent(event) {
    event.target = this;
    this._invokeListeners(event, true);
    if (!event.immediatePropagationStopped) {
      this._invokeListeners(event, false);
    }
    return !event.defaultPrevented;
  }
}

function matchesSimpleSelector(el, simple) {
  let rest = simple.trim();
  if (!rest) {
    return false;
  }
  const tagMatch = rest.match(/^[a-zA-Z][a-zA-Z0-9-]*/);
  if (tagMatch) {
    if (el.tagName !== tagMatch[0].toUpperCase()) {
      return false;
    }
    rest = rest.slice(tagMatch[0].length);
  }
  while (rest.length > 0) {
    if (rest[0] === "#") {
      const m = rest.match(/^#([a-zA-Z0-9_-]+)/);
      if (!m || el.id !== m[1]) {
        return false;
      }
      rest = rest.slice(m[0].length);
    } else if (rest[0] === ".") {
      const m = rest.match(/^\.([a-zA-Z0-9_-]+)/);
      if (!m || !el.classList.contains(m[1])) {
        return false;
      }
      rest = rest.slice(m[0].length);
    } else if (rest[0] === "[") {
      const m = rest.match(/^\[([a-zA-Z0-9_-]+)(?:=(?:"([^"]*)"|'([^']*)'|([^\]]*)))?\]/);
      if (!m) {
        return false;
      }
      const attrName = m[1];
      const expected = m[2] ?? m[3] ?? m[4];
      if (!el.hasAttribute(attrName)) {
        return false;
      }
      if (expected !== undefined && el.getAttribute(attrName) !== expected) {
        return false;
      }
      rest = rest.slice(m[0].length);
    } else {
      return false;
    }
  }
  return true;
}

function matchesSelector(el, selector) {
  for (const branch of selector.split(",")) {
    const parts = branch.trim().split(/\s+/).filter(Boolean);
    if (parts.length === 0) {
      continue;
    }
    if (!matchesSimpleSelector(el, parts[parts.length - 1])) {
      continue;
    }
    let idx = parts.length - 2;
    let cur = el.parentNode;
    while (idx >= 0 && cur && cur.nodeType === 1) {
      if (matchesSimpleSelector(cur, parts[idx])) {
        idx -= 1;
      }
      cur = cur.parentNode;
    }
    if (idx < 0) {
      return true;
    }
  }
  return false;
}

class FakeElement extends FakeEventTarget {
  constructor(tagName, ownerDocument) {
    super();
    this.tagName = String(tagName).toUpperCase();
    this.nodeType = 1;
    this.ownerDocument = ownerDocument;
    this.parentNode = null;
    this.children = [];
    this._attrs = new Map();
    this._classes = new Set();
    this._text = "";
    this.value = "";
    this.checked = false;
    this.disabled = false;
    this.open = false;
    this.title = "";
    this.placeholder = "";
    this.type = "";
    this.readOnly = false;
    this.contentEditable = "inherit";
    this.clientWidth = 800;
    this.clientHeight = 600;
    this.scrollHeight = 100;
    this.scrollTop = 0;
    this.scrollLeft = 0;
    this._styleProps = new Map();
    this.style = new Proxy(
      {
        setProperty: (k, v) => this._styleProps.set(k, String(v)),
        removeProperty: (k) => this._styleProps.delete(k),
        getPropertyValue: (k) => this._styleProps.get(k) || "",
      },
      {
        get: (target, prop) => (prop in target ? target[prop] : (this._styleProps.get(prop) || "")),
        set: (target, prop, value) => {
          this._styleProps.set(prop, String(value));
          return true;
        },
      },
    );
    this.classList = {
      add: (...names) => {
        for (const n of names) {
          if (n) {
            this._classes.add(n);
          }
        }
      },
      remove: (...names) => {
        for (const n of names) {
          this._classes.delete(n);
        }
      },
      toggle: (name, force) => {
        if (force === undefined) {
          if (this._classes.has(name)) {
            this._classes.delete(name);
            return false;
          }
          this._classes.add(name);
          return true;
        }
        if (force) {
          this._classes.add(name);
          return true;
        }
        this._classes.delete(name);
        return false;
      },
      contains: (name) => this._classes.has(name),
    };
    this.dataset = new Proxy(
      {},
      {
        get: (_, prop) => {
          if (typeof prop !== "string") {
            return undefined;
          }
          const attr = `data-${camelToKebab(prop)}`;
          return this._attrs.has(attr) ? this._attrs.get(attr) : undefined;
        },
        set: (_, prop, value) => {
          if (typeof prop === "string") {
            this._attrs.set(`data-${camelToKebab(prop)}`, String(value));
          }
          return true;
        },
        deleteProperty: (_, prop) => {
          if (typeof prop === "string") {
            this._attrs.delete(`data-${camelToKebab(prop)}`);
          }
          return true;
        },
        ownKeys: () =>
          Array.from(this._attrs.keys())
            .filter((k) => k.startsWith("data-"))
            .map((k) => kebabToCamel(k.slice(5))),
      },
    );
  }
  get id() {
    return this._attrs.get("id") || "";
  }
  set id(val) {
    this._attrs.set("id", String(val));
  }
  get className() {
    return Array.from(this._classes).join(" ");
  }
  set className(val) {
    this._classes = new Set(String(val || "").split(/\s+/).filter(Boolean));
  }
  get hidden() {
    return this._attrs.has("hidden");
  }
  set hidden(val) {
    if (val) {
      this._attrs.set("hidden", "");
    } else {
      this._attrs.delete("hidden");
    }
  }
  get isContentEditable() {
    return this.contentEditable === "true";
  }
  get childNodes() {
    return this.children;
  }
  get firstElementChild() {
    return this.children[0] || null;
  }
  get childElementCount() {
    return this.children.length;
  }
  get textContent() {
    if (this.children.length === 0) {
      return this._text;
    }
    return this._text + this.children.map((c) => c.textContent).join("");
  }
  set textContent(val) {
    for (const c of this.children) {
      c.parentNode = null;
    }
    this.children = [];
    this._text = val === null || val === undefined ? "" : String(val);
  }
  getAttribute(name) {
    const key = String(name).toLowerCase();
    if (key === "class") {
      return this.className;
    }
    return this._attrs.has(key) ? this._attrs.get(key) : null;
  }
  hasAttribute(name) {
    const key = String(name).toLowerCase();
    if (key === "class") {
      return this._classes.size > 0;
    }
    return this._attrs.has(key);
  }
  setAttribute(name, value) {
    const key = String(name).toLowerCase();
    const str = String(value);
    if (key === "class") {
      this.className = str;
      return;
    }
    this._attrs.set(key, str);
    if (key === "value") {
      this.value = str;
    } else if (key === "type") {
      this.type = str;
    } else if (key === "disabled") {
      this.disabled = true;
    } else if (key === "placeholder") {
      this.placeholder = str;
    } else if (key === "title") {
      this.title = str;
    } else if (key === "open") {
      this.open = true;
    }
  }
  removeAttribute(name) {
    const key = String(name).toLowerCase();
    this._attrs.delete(key);
    if (key === "disabled") {
      this.disabled = false;
    } else if (key === "open") {
      this.open = false;
    }
  }
  appendChild(node) {
    if (typeof node === "string") {
      this._text += node;
      return node;
    }
    if (!node) {
      return node;
    }
    if (node.parentNode && node.parentNode !== this) {
      node.parentNode.removeChild(node);
    } else if (node.parentNode === this) {
      this.children = this.children.filter((c) => c !== node);
    }
    node.parentNode = this;
    this.children.push(node);
    return node;
  }
  append(...nodes) {
    for (const n of nodes) {
      this.appendChild(n);
    }
  }
  removeChild(node) {
    const idx = this.children.indexOf(node);
    if (idx >= 0) {
      this.children.splice(idx, 1);
      node.parentNode = null;
    }
    return node;
  }
  replaceChildren(...nodes) {
    for (const c of this.children) {
      c.parentNode = null;
    }
    this.children = [];
    this._text = "";
    this.append(...nodes);
  }
  remove() {
    if (this.parentNode) {
      this.parentNode.removeChild(this);
    }
  }
  contains(other) {
    let cur = other;
    while (cur) {
      if (cur === this) {
        return true;
      }
      cur = cur.parentNode;
    }
    return false;
  }
  closest(selector) {
    let cur = this;
    while (cur && cur.nodeType === 1) {
      if (matchesSelector(cur, selector)) {
        return cur;
      }
      cur = cur.parentNode;
    }
    return null;
  }
  querySelectorAll(selector) {
    const results = [];
    const visit = (node) => {
      for (const child of node.children) {
        if (matchesSelector(child, selector)) {
          results.push(child);
        }
        visit(child);
      }
    };
    visit(this);
    return results;
  }
  querySelector(selector) {
    return this.querySelectorAll(selector)[0] || null;
  }
  getBoundingClientRect() {
    return {
      left: 0,
      top: 0,
      right: this.clientWidth,
      bottom: this.clientHeight,
      width: this.clientWidth,
      height: this.clientHeight,
    };
  }
  dispatchEvent(event) {
    const ancestors = [];
    let cur = this;
    while (cur) {
      ancestors.push(cur);
      cur = cur.parentNode;
    }
    const chain = [this.ownerDocument._window, this.ownerDocument, ...ancestors.reverse()];
    event.target = this;
    for (const node of chain) {
      if (!node || event.propagationStopped) {
        break;
      }
      node._invokeListeners(event, true);
    }
    if (!event.propagationStopped) {
      this._invokeListeners(event, false);
    }
    if (event.bubbles && !event.propagationStopped) {
      for (let i = chain.length - 2; i >= 0; --i) {
        if (event.propagationStopped) {
          break;
        }
        chain[i]?._invokeListeners(event, false);
      }
    }
    return !event.defaultPrevented;
  }
  focus() {
    const prev = this.ownerDocument.activeElement;
    if (prev === this) {
      return;
    }
    this.ownerDocument.activeElement = this;
    this.dispatchEvent(new FakeEvent("focus", { bubbles: false }));
    this.dispatchEvent(new FakeEvent("focusin", { bubbles: true }));
  }
  blur() {
    if (this.ownerDocument.activeElement === this) {
      this.ownerDocument.activeElement = this.ownerDocument.body;
      this.dispatchEvent(new FakeEvent("blur", { bubbles: false }));
    }
  }
  click() {
    if (this.disabled) {
      return;
    }
    if (this.tagName === "INPUT" && this.type === "checkbox") {
      this.checked = !this.checked;
    }
    const ev = new FakeEvent("click", { bubbles: true, cancelable: true });
    this.dispatchEvent(ev);
    if (!ev.defaultPrevented && this.tagName === "BUTTON" && this.type === "submit") {
      const form = this.closest("form");
      if (form) {
        form.dispatchEvent(new FakeEvent("submit", { bubbles: true, cancelable: true }));
      }
    }
  }
  showModal() {
    this.open = true;
    this._attrs.set("open", "");
  }
  close() {
    if (!this.open) {
      return;
    }
    this.open = false;
    this._attrs.delete("open");
    this.dispatchEvent(new FakeEvent("close", { bubbles: false }));
  }
  scrollIntoView() {
    this.ownerDocument._lastScrolledIntoView = this;
  }
  setSelectionRange() {}
}

class FakeDocument extends FakeEventTarget {
  constructor(win) {
    super();
    this._window = win;
    this.documentElement = new FakeElement("html", this);
    this.body = new FakeElement("body", this);
    this.documentElement.appendChild(this.body);
    this.activeElement = this.body;
    this.visibilityState = "visible";
    this._hasFocus = true;
    this.fonts = null;
    this._lastScrolledIntoView = null;
  }
  hasFocus() {
    return this._hasFocus;
  }
  createElement(tag) {
    return new FakeElement(tag, this);
  }
  getElementById(id) {
    return this.documentElement.querySelector(`#${id}`);
  }
  querySelector(selector) {
    return this.documentElement.querySelector(selector);
  }
  querySelectorAll(selector) {
    return this.documentElement.querySelectorAll(selector);
  }
  execCommand() {
    return false;
  }
}

function populateDocumentFromHtml(doc, html) {
  // Strip doctype, comments, script/style bodies so only markup tags remain.
  const cleaned = html
    .replace(/<!doctype[^>]*>/gi, "")
    .replace(/<!--[\s\S]*?-->/g, "")
    .replace(/<script\b[^>]*>[\s\S]*?<\/script>/gi, "")
    .replace(/<style\b[^>]*>[\s\S]*?<\/style>/gi, "");

  const bodyMatch = cleaned.match(/<body\b[^>]*>([\s\S]*?)<\/body>/i);
  const bodyHtml = bodyMatch ? bodyMatch[1] : cleaned;
  const stack = [doc.body];
  const tokenRe = /<(\/?)([a-zA-Z][a-zA-Z0-9-]*)([^>]*)>|([^<]+)/g;
  let match;
  while ((match = tokenRe.exec(bodyHtml)) !== null) {
    const [, isClose, rawTag, rawAttrs, text] = match;
    if (text !== undefined) {
      const trimmed = decodeEntities(text);
      if (trimmed.trim().length > 0) {
        stack[stack.length - 1]._text += trimmed;
      }
      continue;
    }
    const tag = rawTag.toUpperCase();
    if (isClose) {
      for (let i = stack.length - 1; i > 0; --i) {
        if (stack[i].tagName === tag) {
          stack.length = i;
          break;
        }
      }
      continue;
    }
    const el = doc.createElement(tag);
    const attrRe = /([a-zA-Z0-9_-]+)(?:\s*=\s*(?:"([^"]*)"|'([^']*)'|([^\s"'>/]+)))?/g;
    let am;
    while ((am = attrRe.exec(rawAttrs || "")) !== null) {
      const attrName = am[1];
      const attrVal = am[2] ?? am[3] ?? am[4] ?? "";
      el.setAttribute(attrName, decodeEntities(attrVal));
    }
    stack[stack.length - 1].appendChild(el);
    const selfClosing = rawAttrs.trim().endsWith("/") || VOID_TAGS.has(tag);
    if (!selfClosing) {
      stack.push(el);
    }
  }
}

function createBrowserEnv(html, options = {}) {
  const timers = new Set();
  const intervals = new Set();
  const sockets = [];
  const terminals = [];
  const encoder = new TextEncoder();
  const decoder = new TextDecoder();

  class FakeWebSocket extends FakeEventTarget {
    static CONNECTING = 0;
    static OPEN = 1;
    static CLOSING = 2;
    static CLOSED = 3;
    constructor(url, protocol) {
      super();
      this.url = url;
      this.protocol = protocol;
      this.readyState = FakeWebSocket.CONNECTING;
      this.binaryType = "arraybuffer";
      this.sent = [];
      sockets.push(this);
    }
    send(data) {
      if (this.readyState !== FakeWebSocket.OPEN) {
        throw new Error("socket not open");
      }
      const bytes = data instanceof Uint8Array
        ? new Uint8Array(data)
        : encoder.encode(String(data));
      this.sent.push(bytes);
    }
    simulateOpen() {
      this.readyState = FakeWebSocket.OPEN;
      this.dispatchEvent(new FakeEvent("open", { bubbles: false }));
    }
    simulateFrame(discriminatorChar, payloadStr) {
      this.dispatchEvent(
        new FakeEvent("message", { bubbles: false, data: `${discriminatorChar}${payloadStr}` }),
      );
    }
    simulateClose() {
      this.readyState = FakeWebSocket.CLOSED;
      this.dispatchEvent(new FakeEvent("close", { bubbles: false }));
    }
  }

  class FakeTerminal {
    constructor(options = {}) {
      this.options = options;
      this.cols = options.cols || 80;
      this.rows = options.rows || 24;
      this.element = null;
      this.helperTextarea = null;
      this._onData = [];
      this._onScroll = [];
      this._customKeyHandler = null;
      this.written = [];
      this.focusCount = 0;
      this.modes = { mouseTrackingMode: "none" };
      this.buffer = {
        active: {
          type: "normal",
          baseY: 0,
          viewportY: 0,
          length: 24,
          getLine: () => null,
        },
      };
      terminals.push(this);
    }
    loadAddon() {}
    open(el) {
      this.element = el;
      const screen = el.ownerDocument.createElement("div");
      screen.className = "xterm-screen";
      const viewport = el.ownerDocument.createElement("div");
      viewport.className = "xterm-viewport";
      const helper = el.ownerDocument.createElement("textarea");
      helper.className = "xterm-helper-textarea";
      this.helperTextarea = helper;
      el.append(screen, viewport, helper);
    }
    focus() {
      this.focusCount += 1;
      if (this.helperTextarea) {
        this.helperTextarea.focus();
      }
    }
    attachCustomKeyEventHandler(fn) {
      this._customKeyHandler = fn;
    }
    onData(fn) {
      this._onData.push(fn);
    }
    emitData(data) {
      for (const fn of this._onData) {
        fn(data);
      }
    }
    onScroll(fn) {
      this._onScroll.push(fn);
    }
    onSelectionChange() {}
    onResize() {}
    write(chunk) {
      this.written.push(chunk);
    }
    scrollLines() {}
    scrollToBottom() {}
    refresh() {}
    hasSelection() {
      return false;
    }
    getSelection() {
      return "";
    }
    clearSelection() {}
    select() {}
    selectAll() {}
    dispose() {}
  }

  const win = new FakeEventTarget();
  const doc = new FakeDocument(win);
  populateDocumentFromHtml(doc, html);

  win.document = doc;
  win.window = win;
  win.self = win;
  win.location = {
    protocol: "http:",
    host: "127.0.0.1:8080",
    origin: "http://127.0.0.1:8080",
    pathname: "/",
    search: typeof options.search === "string" ? options.search : "",
    replace() {},
    reload() {},
  };
  win.innerWidth = 1280;
  win.innerHeight = 800;
  win.visualViewport = null;
  win.navigator = { clipboard: null, platform: "Linux", userAgent: "Test" };
  if (options.serviceWorker) {
    win.navigator.serviceWorker = options.serviceWorker;
  }
  win.matchMedia = () => ({ matches: false });
  win.scrollTo = () => {};
  win.postMessage = () => {};

  const rafQueue = [];
  const contextObj = {
    window: win,
    document: doc,
    self: win,
    location: win.location,
    navigator: win.navigator,
    Event: FakeEvent,
    CustomEvent: FakeCustomEvent,
    WebSocket: FakeWebSocket,
    Terminal: FakeTerminal,
    FitAddon: { FitAddon: class { fit() {} } },
    WebglAddon: {
      WebglAddon: class {
        onContextLoss() {}
        dispose() {}
      },
    },
    ResizeObserver: class {
      observe() {}
      disconnect() {}
    },
    TextEncoder,
    TextDecoder,
    URLSearchParams,
    Uint8Array,
    DataView,
    BigInt,
    Map,
    Set,
    Promise,
    JSON,
    Math,
    Number,
    String,
    Boolean,
    Array,
    Object,
    Date,
    RegExp,
    Error,
    encodeURIComponent,
    decodeURIComponent,
    atob,
    btoa,
    console,
    performance,
    fetch: async () => ({ ok: true, status: 200, json: async () => ({}) }),
    requestAnimationFrame: (cb) => {
      const id = rafQueue.length + 1;
      rafQueue.push({ id, cb });
      return id;
    },
    cancelAnimationFrame: (id) => {
      const idx = rafQueue.findIndex((entry) => entry.id === id);
      if (idx >= 0) {
        rafQueue.splice(idx, 1);
      }
    },
    setTimeout: (fn, ms) => {
      const id = setTimeout(() => {
        timers.delete(id);
        fn();
      }, Math.min(Number(ms || 0), 50));
      id.unref?.();
      timers.add(id);
      return id;
    },
    clearTimeout: (id) => {
      timers.delete(id);
      clearTimeout(id);
    },
    setInterval: (fn, ms) => {
      const id = setInterval(fn, Math.max(Number(ms || 1000), 1000));
      id.unref?.();
      intervals.add(id);
      return id;
    },
    clearInterval: (id) => {
      intervals.delete(id);
      clearInterval(id);
    },
  };
  win.CustomEvent = FakeCustomEvent;
  win.Event = FakeEvent;
  win.requestAnimationFrame = contextObj.requestAnimationFrame;
  win.cancelAnimationFrame = contextObj.cancelAnimationFrame;

  const ctx = vm.createContext(contextObj);

  function flushRaf() {
    while (rafQueue.length > 0) {
      const next = rafQueue.shift();
      next.cb(performance.now());
    }
  }

  function decodedFrames(ws) {
    return ws.sent.map((bytes) => {
      const kind = String.fromCharCode(bytes[0]);
      const text = decoder.decode(bytes.slice(1));
      let json = null;
      try {
        json = JSON.parse(text);
      } catch (_) {}
      return { kind, text, json, bytes };
    });
  }

  function cleanup() {
    for (const id of timers) {
      clearTimeout(id);
    }
    for (const id of intervals) {
      clearInterval(id);
    }
    timers.clear();
    intervals.clear();
  }

  return {
    ctx,
    window: win,
    document: doc,
    sockets,
    terminals,
    flushRaf,
    decodedFrames,
    cleanup,
  };
}

function makeDetail(overrides = {}) {
  return {
    id: "disc-1",
    topic: "Storage engine selection",
    workspacePath: "/tmp/external-proj",
    isGitRepository: false,
    state: "unread",
    stateLabel: "Unread",
    resolutionStatus: "verified",
    resolutionLabel: "Agreed",
    summaryRevision: 4,
    burstNumber: 1,
    turnCount: 2,
    burstInProgress: false,
    paused: false,
    handoffEligible: true,
    handoffIneligibleReason: "",
    hasLiveImplementer: false,
    boundImplementerSessionId: null,
    boundImplementerProvider: null,
    boundImplementerProviderLabel: null,
    currentBrief: "Use JSONL log for append-only audit trail.",
    handoffPromptPreview: "Implement the JSONL storage engine.\n",
    participants: [
      { wire: "antigravity", label: "Agy" },
      { wire: "codex", label: "Codex" },
    ],
    points: [
      {
        pointId: "p1",
        title: "Storage format",
        revision: 1,
        consensus: "agreed",
        consensusLabel: "Agreed",
        recommendation: "JSONL",
        stances: [
          { provider: "antigravity", providerLabel: "Agy", stance: "support", stanceLabel: "Support", rationale: "Simple", turnNumber: 1 },
          { provider: "codex", providerLabel: "Codex", stance: "support", stanceLabel: "Support", rationale: "Auditable", turnNumber: 2 },
        ],
      },
    ],
    batchedUserDecisions: [
      {
        id: "u1",
        question: "Pick storage backend",
        recommendation: "JSONL",
        options: ["SQLite", "JSONL"],
      },
      {
        id: "u10",
        question: "Pick layout",
        recommendation: "Flat",
        options: ["Flat", "Sharded"],
      },
      {
        id: "u2",
        question: "Provide any custom deployment constraint",
        recommendation: "",
        options: [],
      },
    ],
    curatedTrail: [],
    nudges: [],
    totalNudges: 0,
    ...overrides,
  };
}

function findButtonByText(root, text) {
  return root.querySelectorAll("button").find((b) => b.textContent.trim() === text) || null;
}

function selectMobileQueueItem(env, textSubstring, tabId = "mobile-tab-agents") {
  env.document.getElementById("mobile-queue-btn").click();
  env.document.getElementById(tabId).click();
  const list = env.document.getElementById("mobile-queue-list");
  const card = list.children.find((el) => el.textContent.includes(textSubstring));
  assert.ok(card, `expected mobile queue card containing "${textSubstring}"`);
  card.click();
}

function assertJsonEqual(actual, expected, message) {
  assert.deepEqual(JSON.parse(JSON.stringify(actual)), expected, message);
}

// ---------------------------------------------------------------------------
// 0. Syntax validation for all compiled browser JS assets
// ---------------------------------------------------------------------------
function testJsSyntaxValidation() {
  new vm.Script(BROWSER_CLIENT_JS, { filename: "browser_client.js" });
  new vm.Script(`(function(){ ${BROWSER_DISCUSSION_JS} })`, { filename: "browser_discussion.js" });
  new vm.Script(MOBILE_JS, { filename: "mobile.js" });
}

// ---------------------------------------------------------------------------
// 1. Desktop createDiscussionController unit behavior (H3, H5, C2, H7, M1, M2, M5)
// ---------------------------------------------------------------------------
function testDesktopDiscussionControllerBehavior() {
  const env = createBrowserEnv(BROWSER_HTML);
  try {
    vm.runInContext(
      `${BROWSER_DISCUSSION_JS}\nwindow.__createDiscussionController = createDiscussionController;`,
      env.ctx,
    );

    let activeOverlay = "none";
    let agentQueue = { activeWorkspacePath: "/tmp/external-proj", activeWorkspaceIsGit: false };
    let allowSend = true;
    const sentDiscussion = [];
    const sentAgent = [];
    let focusActiveTerminalCalls = 0;

    const controller = env.window.__createDiscussionController({
      getActiveOverlay: () => activeOverlay,
      getAgentQueue: () => agentQueue,
      sendDiscussionAction: (payload) => {
        if (!allowSend) {
          return false;
        }
        sentDiscussion.push(payload);
        return true;
      },
      sendAgentAction: (payload) => sentAgent.push(payload),
      revealLedgerItem: () => {},
      armPendingDesktopClaim: () => {},
      focusActiveTerminal: () => {
        focusActiveTerminalCalls += 1;
      },
      onPanelStateChange: () => {},
    });

    // H3: Opening discussion panel blurs an existing xterm helper textarea and focuses #discussion-panel.
    const fakeXtermHelper = env.document.createElement("textarea");
    env.document.getElementById("terminal").append(fakeXtermHelper);
    fakeXtermHelper.focus();
    assert.equal(env.document.activeElement, fakeXtermHelper);

    controller.openDiscussion("disc-1");
    assert.equal(env.document.getElementById("discussion-panel").hidden, false);
    assert.equal(env.document.activeElement, env.document.getElementById("discussion-panel"));

    // M5: markSeen must not poison lastAckedRevisionById when disconnected, and must send after reconnect.
    allowSend = false;
    env.window.dispatchEvent(
      new FakeCustomEvent("moe-ui-event", {
        detail: { event: "discussionDetail", discussion: makeDetail({ summaryRevision: 4, state: "unread" }) },
      }),
    );
    assert.equal(sentDiscussion.filter((a) => a.action === "markSeen").length, 0);

    allowSend = true;
    controller.onSocketOpen();
    const markSeenCalls = sentDiscussion.filter((a) => a.action === "markSeen");
    assert.equal(markSeenCalls.length, 1);
    assert.equal(markSeenCalls[0].discussionId, "disc-1");
    assert.equal(markSeenCalls[0].summaryRevision, 4);

    // H5: Decision option switching (SQLite -> JSONL -> deselect -> reselect u1 + u10 + u2 optionless).
    const bodyEl = env.document.getElementById("discussion-body");
    const nudgeInput = env.document.getElementById("discussion-nudge-input");
    const nudgeSendBtn = env.document.getElementById("discussion-nudge-send");

    findButtonByText(bodyEl, "SQLite").click();
    findButtonByText(bodyEl, "JSONL").click();
    assert.equal(nudgeInput.value, "", "option selection must not mutate free-form textarea");

    // Deselect JSONL leaves zero stale answers.
    findButtonByText(bodyEl, "JSONL").click();
    assert.equal(env.document.getElementById("discussion-composer-chips").hidden, true);

    // Select JSONL for u1, Flat for u10, and Answer in nudge for optionless u2, plus custom note.
    findButtonByText(bodyEl, "JSONL").click();
    findButtonByText(bodyEl, "Flat").click();
    const answerBtns = bodyEl.querySelectorAll("button").filter((b) => b.textContent.trim() === "Answer in nudge");
    assert.equal(answerBtns.length, 1, "optionless u2 must expose Answer in nudge button");
    answerBtns[0].click();
    nudgeInput.value = "Keep WAL mode";

    // M5: Disconnected submitNudge preserves draft and decision selections.
    allowSend = false;
    nudgeSendBtn.click();
    assert.equal(nudgeInput.value, "Keep WAL mode");
    assert.equal(env.document.getElementById("discussion-composer-notice").hidden, false);
    assert.equal(env.document.getElementById("discussion-composer-chips").hidden, false);

    // Connected submit emits exact structured lines with requestId and preserves draft until server confirms.
    allowSend = true;
    sentDiscussion.length = 0;
    nudgeSendBtn.click();
    assert.equal(sentDiscussion.length, 1);
    const nudgeReq1 = sentDiscussion[0].requestId;
    assert.ok(typeof nudgeReq1 === "string" && nudgeReq1.startsWith("dnu-"));
    assertJsonEqual(sentDiscussion[0], {
      action: "nudge",
      discussionId: "disc-1",
      message: "Keep WAL mode",
      answeredDecisionIds: ["u1", "u10", "u2"],
      selectedOptions: [
        { decisionId: "u1", optionIndex: 1 },
        { decisionId: "u10", optionIndex: 0 },
      ],
      requestId: nudgeReq1,
    });
    assert.equal(nudgeInput.value, "Keep WAL mode", "draft must stay preserved until correlated discussionNudgeResult");
    assert.equal(nudgeSendBtn.disabled, true);
    env.window.dispatchEvent(
      new FakeCustomEvent("moe-ui-event", {
        detail: {
          event: "discussionNudgeResult",
          requestId: nudgeReq1,
          discussionId: "disc-1",
          ok: true,
        },
      }),
    );
    assert.equal(nudgeInput.value, "");
    assert.equal(nudgeSendBtn.disabled, false);
    assert.equal(env.document.getElementById("discussion-composer-chips").hidden, true);

    // H7: Ineligible discussion disables "Hand off" button and cannot open dialog.
    env.window.dispatchEvent(
      new FakeCustomEvent("moe-ui-event", {
        detail: {
          event: "discussionDetail",
          discussion: makeDetail({
            state: "working",
            burstInProgress: true,
            handoffEligible: false,
            handoffIneligibleReason: "Turn in progress",
          }),
        },
      }),
    );
    const headerActions = env.document.getElementById("discussion-header-actions");
    const disabledHandoffBtn = findButtonByText(headerActions, "Hand off");
    assert.ok(disabledHandoffBtn);
    assert.equal(disabledHandoffBtn.disabled, true);
    disabledHandoffBtn.click();
    assert.equal(env.document.getElementById("discussion-handoff-dialog").open, false);

    // C2 + H7: Eligible detail opens handoff dialog bound to immutable disc-1 rev 4.
    env.window.dispatchEvent(
      new FakeCustomEvent("moe-ui-event", {
        detail: {
          event: "discussionDetail",
          discussion: makeDetail({
            id: "disc-1",
            summaryRevision: 4,
            handoffEligible: true,
            hasLiveImplementer: true,
            boundImplementerSessionId: "agent-old",
          }),
        },
      }),
    );
    findButtonByText(headerActions, "Hand off").click();
    const handoffDialog = env.document.getElementById("discussion-handoff-dialog");
    const handoffPrompt = env.document.getElementById("discussion-handoff-prompt");
    const handoffSubmit = env.document.getElementById("discussion-handoff-submit");
    const handoffStale = env.document.getElementById("discussion-handoff-stale");
    const handoffRefresh = env.document.getElementById("discussion-handoff-refresh");
    const handoffReplaceWrap = env.document.getElementById("discussion-handoff-replace-wrap");
    const handoffReplaceCheck = env.document.getElementById("discussion-handoff-replace");
    const handoffError = env.document.getElementById("discussion-handoff-error");

    assert.equal(handoffDialog.open, true);
    assert.equal(handoffReplaceWrap.hidden, false);
    assert.equal(handoffStale.hidden, true);
    handoffPrompt.value = "Edited verbatim prompt\nwith newline\n";

    // Broadcast openDiscussion("disc-2") + detail("disc-2") while dialog open must NOT retarget handoff!
    env.window.dispatchEvent(
      new FakeCustomEvent("moe-ui-event", {
        detail: { event: "openDiscussion", discussionId: "disc-2" },
      }),
    );
    env.window.dispatchEvent(
      new FakeCustomEvent("moe-ui-event", {
        detail: { event: "discussionDetail", discussion: makeDetail({ id: "disc-2", summaryRevision: 9 }) },
      }),
    );

    // Live implementer guard blocks submit until checkbox checked.
    sentDiscussion.length = 0;
    handoffSubmit.click();
    assert.equal(sentDiscussion.length, 0);
    assert.equal(handoffError.hidden, false);

    // Updating disc-1 to rev 5 marks dialog stale and blocks submission until Refresh Preview clicked.
    env.window.dispatchEvent(
      new FakeCustomEvent("moe-ui-event", {
        detail: {
          event: "discussionDetail",
          discussion: makeDetail({
            id: "disc-1",
            summaryRevision: 5,
            handoffEligible: true,
            hasLiveImplementer: true,
            boundImplementerSessionId: "agent-old",
            handoffPromptPreview: "Updated rev 5 preview\n",
          }),
        },
      }),
    );
    assert.equal(handoffStale.hidden, false);
    assert.equal(handoffSubmit.disabled, true);

    handoffRefresh.click();
    assert.equal(handoffStale.hidden, true);
    assert.equal(handoffSubmit.disabled, false);
    assert.equal(handoffPrompt.value, "Updated rev 5 preview\n");

    // Check replace box and submit -> must target disc-1 (NOT disc-2!) at rev 5 with allowReplaceLiveImplementer=true.
    handoffReplaceCheck.click();
    handoffPrompt.value = "Final rev 5 prompt\n";
    sentDiscussion.length = 0;
    handoffSubmit.click();
    assert.equal(sentDiscussion.length, 1);
    const handoffReq1 = sentDiscussion[0].requestId;
    assert.ok(typeof handoffReq1 === "string" && handoffReq1.startsWith("dho-"));
    assertJsonEqual(sentDiscussion[0], {
      action: "handoff",
      discussionId: "disc-1",
      summaryRevision: 5,
      provider: "codex",
      prompt: "Final rev 5 prompt\n",
      allowReplaceLiveImplementer: true,
      requestId: handoffReq1,
    });
    // Dialog stays open awaiting correlated confirmation!
    assert.equal(handoffDialog.open, true);
    assert.equal(handoffSubmit.disabled, true);

    // R2-H4: parent.status with openDiscussionId="disc-2" (broadcast switch) + unrelated notice MUST NOT
    // prematurely close the handoff dialog or corrupt it while waiting for discussionHandoffResult!
    controller.applyAgentQueueStatus({
      openDiscussionId: "disc-2",
      notice: "Unrelated queue notice",
      sessions: [{ kind: "discussion", id: "disc-1", boundImplementerSessionId: "agent-old" }],
    });
    assert.equal(handoffDialog.open, true, "broadcast openDiscussionId must not close pending handoff dialog");
    assert.equal(handoffPrompt.value, "Final rev 5 prompt\n");
    assert.equal(handoffSubmit.disabled, true);

    // Uncorrelated handoffResult (wrong requestId) is ignored.
    env.window.dispatchEvent(
      new FakeCustomEvent("moe-ui-event", {
        detail: {
          event: "discussionHandoffResult",
          requestId: "dho-wrong-999",
          discussionId: "disc-1",
          ok: false,
          error: "Wrong request error",
        },
      }),
    );
    assert.equal(handoffSubmit.disabled, true);
    assert.equal(handoffError.hidden, true);

    // Correlated rejection keeps dialog open, preserves edited prompt, re-enables submit, and shows exact error.
    env.window.dispatchEvent(
      new FakeCustomEvent("moe-ui-event", {
        detail: {
          event: "discussionHandoffResult",
          requestId: handoffReq1,
          discussionId: "disc-1",
          ok: false,
          error: "Handoff failed: directory missing",
        },
      }),
    );
    assert.equal(handoffDialog.open, true);
    assert.equal(handoffPrompt.value, "Final rev 5 prompt\n");
    assert.equal(handoffSubmit.disabled, false);
    assert.equal(handoffError.textContent, "Handoff failed: directory missing");

    // Re-submitting and receiving the IDENTICAL error string again must still clear pending state and show error!
    sentDiscussion.length = 0;
    handoffSubmit.click();
    assert.equal(sentDiscussion.length, 1);
    const handoffReq2 = sentDiscussion[0].requestId;
    assert.notEqual(handoffReq2, handoffReq1);
    env.window.dispatchEvent(
      new FakeCustomEvent("moe-ui-event", {
        detail: {
          event: "discussionHandoffResult",
          requestId: handoffReq2,
          discussionId: "disc-1",
          ok: false,
          error: "Handoff failed: directory missing",
        },
      }),
    );
    assert.equal(handoffDialog.open, true);
    assert.equal(handoffSubmit.disabled, false);
    assert.equal(handoffError.textContent, "Handoff failed: directory missing");

    // Correlated success closes dialog!
    sentDiscussion.length = 0;
    handoffSubmit.click();
    const handoffReq3 = sentDiscussion[0].requestId;
    env.window.dispatchEvent(
      new FakeCustomEvent("moe-ui-event", {
        detail: {
          event: "discussionHandoffResult",
          requestId: handoffReq3,
          discussionId: "disc-1",
          ok: true,
          sessionId: "agent-replaced-2",
        },
      }),
    );
    assert.equal(handoffDialog.open, false);

    // Disconnect while pending preserves handoff dialog and edited prompt on disc-2.
    controller.openDiscussion("disc-2");
    env.window.dispatchEvent(
      new FakeCustomEvent("moe-ui-event", {
        detail: {
          event: "discussionDetail",
          discussion: makeDetail({
            id: "disc-2",
            summaryRevision: 9,
            handoffEligible: true,
            hasLiveImplementer: false,
            boundImplementerSessionId: null,
          }),
        },
      }),
    );
    findButtonByText(headerActions, "Hand off").click();
    handoffPrompt.value = "Custom disc-2 prompt";
    sentDiscussion.length = 0;
    handoffSubmit.click();
    assert.equal(handoffDialog.open, true);
    controller.onSocketClose();
    assert.equal(handoffDialog.open, true, "disconnect must preserve handoff dialog and prompt");
    assert.equal(handoffPrompt.value, "Custom disc-2 prompt");
    assert.equal(handoffError.hidden, false);

    // Re-submit: uncorrelated discussionDetail with competing binding MUST NOT close dialog;
    // ONLY correlated discussionHandoffResult(ok=true) closes it!
    sentDiscussion.length = 0;
    handoffSubmit.click();
    const disc2HandoffReq = sentDiscussion[0].requestId;
    assert.ok(typeof disc2HandoffReq === "string" && disc2HandoffReq.startsWith("dho-"));
    env.window.dispatchEvent(
      new FakeCustomEvent("moe-ui-event", {
        detail: {
          event: "discussionDetail",
          discussion: makeDetail({
            id: "disc-2",
            summaryRevision: 9,
            boundImplementerSessionId: "agent-competing-99",
          }),
        },
      }),
    );
    assert.equal(handoffDialog.open, true, "competing discussionDetail binding must not close pending handoff dialog");
    env.window.dispatchEvent(
      new FakeCustomEvent("moe-ui-event", {
        detail: {
          event: "discussionHandoffResult",
          requestId: disc2HandoffReq,
          discussionId: "disc-2",
          ok: true,
          sessionId: "agent-new-7",
        },
      }),
    );
    assert.equal(handoffDialog.open, false);

    // M1 + M2: Transcript correlation, lossless prose byte-offset continuation, and socket-close reset.
    sentDiscussion.length = 0;
    const toggleBtn = env.document.getElementById("discussion-transcript-toggle");
    toggleBtn.click();
    const loadReq1 = sentDiscussion.find((a) => a.action === "loadTranscript");
    assert.ok(loadReq1 && typeof loadReq1.requestId === "string" && loadReq1.requestId.length > 0);
    assert.equal(loadReq1.fromIndex, 0);
    assert.equal(loadReq1.fromProseByteOffset, 0);

    // Uncorrelated response (wrong requestId) is ignored.
    env.window.dispatchEvent(
      new FakeCustomEvent("moe-ui-event", {
        detail: {
          event: "discussionTranscriptPage",
          discussionId: "disc-2",
          requestId: "wrong-req-id",
          fromIndex: 0,
          fromProseByteOffset: 0,
          totalTurns: 1,
          nextIndex: 1,
          nextProseByteOffset: 0,
          hasMore: false,
          turns: [{ turnNumber: 1, burstNumber: 1, provider: "antigravity", role: "propose", verdict: "propose", prose: "STALE" }],
        },
      }),
    );
    assert.equal(bodyEl.querySelectorAll(".disc-turn-card").length, 0);

    // Correlated page 1: partial prose chunk.
    env.window.dispatchEvent(
      new FakeCustomEvent("moe-ui-event", {
        detail: {
          event: "discussionTranscriptPage",
          discussionId: "disc-2",
          requestId: loadReq1.requestId,
          fromIndex: 0,
          fromProseByteOffset: 0,
          totalTurns: 1,
          nextIndex: 0,
          nextProseByteOffset: 7,
          hasMore: true,
          turns: [{
            turnNumber: 1,
            burstNumber: 1,
            provider: "antigravity",
            providerLabel: "Agy",
            role: "propose",
            verdict: "propose",
            prose: "Part A ",
            proseTruncated: true,
            proseByteOffset: 0,
            proseTotalBytes: 13,
          }],
        },
      }),
    );
    const loadMoreBtn = findButtonByText(bodyEl, "Load remaining prose (Turn 1/1)");
    assert.ok(loadMoreBtn, "expected remaining-prose continuation button");

    sentDiscussion.length = 0;
    loadMoreBtn.click();
    const loadReq2 = sentDiscussion.find((a) => a.action === "loadTranscript");
    assert.ok(loadReq2);
    assert.equal(loadReq2.fromIndex, 0);
    assert.equal(loadReq2.fromProseByteOffset, 7);

    // Correlated page 2: continuation chunk appends losslessly.
    env.window.dispatchEvent(
      new FakeCustomEvent("moe-ui-event", {
        detail: {
          event: "discussionTranscriptPage",
          discussionId: "disc-2",
          requestId: loadReq2.requestId,
          fromIndex: 0,
          fromProseByteOffset: 7,
          totalTurns: 1,
          nextIndex: 1,
          nextProseByteOffset: 0,
          hasMore: false,
          turns: [{
            turnNumber: 1,
            burstNumber: 1,
            provider: "antigravity",
            providerLabel: "Agy",
            role: "propose",
            verdict: "propose",
            prose: "Part B",
            proseTruncated: false,
            proseByteOffset: 7,
            proseTotalBytes: 13,
          }],
        },
      }),
    );
    const turnProse = bodyEl.querySelector(".disc-turn-prose");
    assert.equal(turnProse.textContent, "Part A Part B");

    // Socket close clears in-flight transcript loading so reconnect can retry cleanly.
    controller.openDiscussion("disc-3");
    env.window.dispatchEvent(
      new FakeCustomEvent("moe-ui-event", {
        detail: { event: "discussionDetail", discussion: makeDetail({ id: "disc-3", turnCount: 1 }) },
      }),
    );
    sentDiscussion.length = 0;
    env.document.getElementById("discussion-transcript-toggle").click();
    assert.equal(sentDiscussion.filter((a) => a.action === "loadTranscript").length, 1);
    controller.onSocketClose();
    sentDiscussion.length = 0;
    controller.onSocketOpen();
    assert.equal(sentDiscussion.filter((a) => a.action === "loadTranscript").length, 1);

    controller.closePanel();
    assert.ok(focusActiveTerminalCalls >= 1);
  } finally {
    env.cleanup();
  }
}

const BRIDGE_PARENT_STATUS = "1";
const BRIDGE_UI_EVENT = "4";
const BROWSER_TERMINAL_INPUT = "0";
const BROWSER_PANE_INPUT = "4";
const BROWSER_DISCUSSION_ACTION = "H";

// ---------------------------------------------------------------------------
// 2. Full Desktop browser_client_js() behavior (H3 terminal isolation, H10 Y/N archive confirm)
// ---------------------------------------------------------------------------
async function testDesktopClientIntegrationBehavior() {
  const env = createBrowserEnv(BROWSER_HTML);
  try {
    vm.runInContext(BROWSER_CLIENT_JS, env.ctx);
    // Let the async IIFE advance past awaitTerminalFont().
    await new Promise((resolve) => setImmediate(resolve));

    assert.equal(env.sockets.length, 1);
    const ws = env.sockets[0];
    ws.simulateOpen();

    // Deliver parent.status with an active pane and NO open discussion.
    ws.simulateFrame(
      BRIDGE_PARENT_STATUS,
      JSON.stringify({
        type: "parent.status",
        trayKey: "anonymous:1",
        trayLabel: "tray 1",
        overlay: "none",
        paneMode: "none",
        paneView: {
          trayKey: "anonymous:1",
          focusedPane: "1",
          maximized: false,
          selection: null,
          move: null,
          layout: { id: "leaf-1", pane: "1" },
        },
        agentQueue: {
          openDiscussionId: "",
          sessions: [],
        },
      }),
    );
    env.flushRaf();

    // Terminal 0 is primary, terminal 1 is pane 1.
    assert.ok(env.terminals.length >= 2);
    const paneTerm = env.terminals[1];
    ws.sent.length = 0;
    paneTerm.emitData("echo ok\r");
    const paneInputsBefore = env.decodedFrames(ws).filter((f) => f.kind === BROWSER_PANE_INPUT);
    assert.equal(paneInputsBefore.length, 1, "pane terminal should send input when discussion closed");

    // Open discussion -> covered pane terminal MUST NOT send input and focus moves into #discussion-panel.
    ws.simulateFrame(
      BRIDGE_PARENT_STATUS,
      JSON.stringify({
        type: "parent.status",
        trayKey: "anonymous:1",
        trayLabel: "tray 1",
        overlay: "none",
        paneMode: "none",
        paneView: {
          trayKey: "anonymous:1",
          focusedPane: "1",
          maximized: false,
          selection: null,
          move: null,
          layout: { id: "leaf-1", pane: "1" },
        },
        agentQueue: {
          openDiscussionId: "disc-1",
          pendingArchiveDiscussionId: "disc-1",
          pendingArchiveDiscussionGeneration: 7,
          pendingArchiveDiscussionTopic: "Storage engine",
          sessions: [
            {
              kind: "discussion",
              id: "disc-1",
              topic: "Storage engine",
              state: "working",
              stateLabel: "Working",
              summaryRevision: 1,
              turnCount: 0,
            },
          ],
        },
      }),
    );
    env.flushRaf();

    assert.equal(env.document.getElementById("discussion-panel").hidden, false);
    assert.equal(env.document.activeElement, env.document.getElementById("discussion-panel"));
    // R2-H2: Archive confirm banner and status bar display actual topic + ID.
    assert.ok(env.document.getElementById("agent-archive-confirm-text").textContent.includes("Storage engine"));
    assert.ok(env.document.getElementById("agent-archive-confirm-text").textContent.includes("disc-1"));
    assert.ok(env.document.getElementById("status").textContent.includes("Storage engine"));
    assert.ok(env.document.getElementById("status").textContent.includes("disc-1"));

    ws.sent.length = 0;
    paneTerm.emitData("rm -rf /\r");
    env.terminals[0].emitData("primary-leak\r");
    const leakedInputs = env.decodedFrames(ws).filter(
      (f) => f.kind === BROWSER_TERMINAL_INPUT || f.kind === BROWSER_PANE_INPUT,
    );
    assert.equal(leakedInputs.length, 0, "covered terminals must never leak keystrokes while discussion is open");

    // H10: Typing 'y' inside #discussion-nudge-input (editable textarea) must NOT confirm archive!
    const nudgeInput = env.document.getElementById("discussion-nudge-input");
    nudgeInput.focus();
    ws.sent.length = 0;
    nudgeInput.dispatchEvent(new FakeEvent("keydown", { key: "y", code: "KeyY" }));
    const confirmWhileTyping = env.decodedFrames(ws).filter(
      (f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "confirmArchive",
    );
    assert.equal(confirmWhileTyping.length, 0, "typing 'y' inside nudge textarea must not trigger confirmArchive");

    // H10: Typing 'y' while focus is on #discussion-panel (non-editable) DOES confirm archive with exact id & generation!
    env.document.getElementById("discussion-panel").focus();
    ws.sent.length = 0;
    env.document.getElementById("discussion-panel").dispatchEvent(
      new FakeEvent("keydown", { key: "y", code: "KeyY" }),
    );
    const confirmKeyFrames = env.decodedFrames(ws).filter(
      (f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "confirmArchive",
    );
    assert.equal(confirmKeyFrames.length, 1);
    assertJsonEqual(confirmKeyFrames[0].json, {
      action: "confirmArchive",
      discussionId: "disc-1",
      confirmationGeneration: 7,
      confirmed: true,
    });

    // Clicking Cancel button sends confirmed: false with exact discussionId + generation.
    ws.sent.length = 0;
    env.document.getElementById("agent-archive-confirm-no").click();
    const cancelBtnFrames = env.decodedFrames(ws).filter(
      (f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "confirmArchive",
    );
    assert.equal(cancelBtnFrames.length, 1);
    assertJsonEqual(cancelBtnFrames[0].json, {
      action: "confirmArchive",
      discussionId: "disc-1",
      confirmationGeneration: 7,
      confirmed: false,
    });

    // R2-H2: If another client replaces pending archive target (disc-1 gen 7 -> disc-2 gen 8)
    // without clearing in between, first 'Y' keystroke MUST disarm instead of archiving disc-2!
    ws.simulateFrame(
      BRIDGE_PARENT_STATUS,
      JSON.stringify({
        type: "parent.status",
        trayKey: "anonymous:1",
        trayLabel: "tray 1",
        overlay: "none",
        paneMode: "none",
        agentQueue: {
          openDiscussionId: "disc-1",
          pendingArchiveDiscussionId: "disc-2",
          pendingArchiveDiscussionGeneration: 8,
          pendingArchiveDiscussionTopic: "Auth overhaul",
          sessions: [
            { kind: "discussion", id: "disc-1", topic: "Storage engine", state: "working", stateLabel: "Working" },
            { kind: "discussion", id: "disc-2", topic: "Auth overhaul", state: "working", stateLabel: "Working" },
          ],
        },
      }),
    );
    const confirmText = env.document.getElementById("agent-archive-confirm-text").textContent;
    assert.ok(confirmText.includes("Auth overhaul") && confirmText.includes("disc-2"));
    assert.ok(confirmText.includes("changed"));

    env.document.getElementById("discussion-panel").focus();
    ws.sent.length = 0;
    env.document.getElementById("discussion-panel").dispatchEvent(
      new FakeEvent("keydown", { key: "y", code: "KeyY" }),
    );
    assert.equal(
      env.decodedFrames(ws).filter((f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "confirmArchive").length,
      0,
      "first Y after replacement must re-arm rather than archiving replacement discussion",
    );
    // Second explicit 'Y' confirms disc-2 generation 8.
    env.document.getElementById("discussion-panel").dispatchEvent(
      new FakeEvent("keydown", { key: "y", code: "KeyY" }),
    );
    const replacedConfirmFrames = env.decodedFrames(ws).filter(
      (f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "confirmArchive",
    );
    assert.equal(replacedConfirmFrames.length, 1);
    assertJsonEqual(replacedConfirmFrames[0].json, {
      action: "confirmArchive",
      discussionId: "disc-2",
      confirmationGeneration: 8,
      confirmed: true,
    });

    // Replacement also guards button click on first click, while Cancel always fires immediately!
    ws.simulateFrame(
      BRIDGE_PARENT_STATUS,
      JSON.stringify({
        type: "parent.status",
        trayKey: "anonymous:1",
        trayLabel: "tray 1",
        overlay: "none",
        paneMode: "none",
        agentQueue: {
          openDiscussionId: "disc-1",
          pendingArchiveDiscussionId: "disc-3",
          pendingArchiveDiscussionGeneration: 9,
          pendingArchiveDiscussionTopic: "Cache layer",
          sessions: [],
        },
      }),
    );
    ws.sent.length = 0;
    env.document.getElementById("agent-archive-confirm-yes").click();
    assert.equal(
      env.decodedFrames(ws).filter((f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "confirmArchive").length,
      0,
      "first click after replacement must re-arm",
    );
    env.document.getElementById("agent-archive-confirm-yes").click();
    const clickConfirmed = env.decodedFrames(ws).filter(
      (f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "confirmArchive",
    );
    assert.equal(clickConfirmed.length, 1);
    assert.equal(clickConfirmed[0].json.discussionId, "disc-3");
    assert.equal(clickConfirmed[0].json.confirmationGeneration, 9);
    assert.equal(clickConfirmed[0].json.confirmed, true);
  } finally {
    env.cleanup();
  }
}

// ---------------------------------------------------------------------------
// 3. Full Mobile mobile_js() behavior (M3, M4, H5, C2, H7, H10, M1, M2, M5)
// ---------------------------------------------------------------------------
function testMobileDiscussionBehavior() {
  const env = createBrowserEnv(MOBILE_HTML);
  try {
    vm.runInContext(MOBILE_JS, env.ctx);
    assert.equal(env.sockets.length, 1);
    const ws = env.sockets[0];
    ws.simulateOpen();

    // M3: Initial parent.status with BOTH an agent session AND openDiscussionId restores openDiscussionId.
    ws.simulateFrame(
      BRIDGE_PARENT_STATUS,
      JSON.stringify({
        type: "parent.status",
        trayKey: "anonymous:1",
        trayLabel: "tray 1",
        panes: [
          { trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "1", busy: false, focused: true, activeTray: true },
          { trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "2", busy: false, focused: false, activeTray: true, agentSessionId: "agent-1" },
        ],
        agentQueue: {
          openDiscussionId: "disc-1",
          sessions: [
            { kind: "agent", id: "agent-1", provider: "codex", providerLabel: "Codex", trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "2", state: "idle", stateLabel: "Idle" },
            { kind: "discussion", id: "disc-1", topic: "Storage engine", state: "unread", stateLabel: "Unread", resolutionStatus: "verified", resolutionLabel: "Agreed", summaryRevision: 3, turnCount: 2 },
          ],
        },
      }),
    );
    assert.equal(env.document.getElementById("mobile-discussion-view").hidden, false);
    assert.equal(env.document.getElementById("mobile-compose-form").hidden, false);

    // M4: Switching to a raw-mode shell pane hides compose form, then switching back to disc-1 MUST unhide it!
    env.document.getElementById("mobile-queue-btn").click();
    env.document.getElementById("mobile-tab-panes").click();
    const shellCard = env.document.getElementById("mobile-queue-list").querySelectorAll(".queue-card")[0];
    assert.ok(shellCard);
    shellCard.click();
    assert.equal(env.document.getElementById("mobile-discussion-view").hidden, true);
    assert.equal(env.document.getElementById("mobile-compose-form").hidden, true, "shell pane enters raw keyboard mode");

    ws.simulateFrame(BRIDGE_UI_EVENT, JSON.stringify({ event: "openDiscussion", discussionId: "disc-1" }));
    assert.equal(env.document.getElementById("mobile-discussion-view").hidden, false);
    assert.equal(env.document.getElementById("mobile-compose-form").hidden, false, "discussion view must restore composer from raw mode");

    // Deliver detail with optionless u2 + options u1.
    ws.simulateFrame(
      BRIDGE_UI_EVENT,
      JSON.stringify({
        event: "discussionDetail",
        discussion: makeDetail({ id: "disc-1", summaryRevision: 3, turnCount: 1 }),
      }),
    );

    const discBody = env.document.getElementById("mobile-discussion-body");
    const composeForm = env.document.getElementById("mobile-compose-form");
    const composeInput = env.document.getElementById("mobile-compose-input");

    // M4 + H5: Option switching + optionless "Answer in nudge" + independent draft.
    findButtonByText(discBody, "SQLite").click();
    findButtonByText(discBody, "JSONL").click();
    const answerInNudgeBtns = discBody.querySelectorAll("button").filter(
      (b) => b.textContent.trim() === "Answer in nudge",
    );
    assert.ok(answerInNudgeBtns.length >= 1, "optionless decision must offer Answer in nudge on mobile");
    answerInNudgeBtns[answerInNudgeBtns.length - 1].click();
    composeInput.value = "Ship it";

    // M5: Disconnected submit preserves mobile draft and selected chips.
    ws.readyState = env.ctx.WebSocket.CLOSED;
    composeForm.dispatchEvent(new FakeEvent("submit", { bubbles: true, cancelable: true }));
    assert.equal(composeInput.value, "Ship it");
    assert.equal(env.document.getElementById("mobile-discussion-chips").hidden, false);

    // Connected submit emits exact nudge with requestId and waits for server confirmation.
    ws.readyState = env.ctx.WebSocket.OPEN;
    ws.sent.length = 0;
    composeForm.dispatchEvent(new FakeEvent("submit", { bubbles: true, cancelable: true }));
    const nudgeFrames = env.decodedFrames(ws).filter(
      (f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "nudge",
    );
    assert.equal(nudgeFrames.length, 1);
    const mNudgeReq1 = nudgeFrames[0].json.requestId;
    assert.ok(typeof mNudgeReq1 === "string" && mNudgeReq1.startsWith("mnu-"));
    assertJsonEqual(nudgeFrames[0].json, {
      action: "nudge",
      discussionId: "disc-1",
      message: "Ship it",
      answeredDecisionIds: ["u1", "u2"],
      selectedOptions: [{ decisionId: "u1", optionIndex: 1 }],
      requestId: mNudgeReq1,
    });
    assert.equal(composeInput.value, "Ship it");
    ws.simulateFrame(
      BRIDGE_UI_EVENT,
      JSON.stringify({
        event: "discussionNudgeResult",
        requestId: mNudgeReq1,
        discussionId: "disc-1",
        ok: true,
      }),
    );
    assert.equal(composeInput.value, "");

    // M1 + M2: Mobile transcript correlation & lossless continuation.
    ws.sent.length = 0;
    findButtonByText(discBody, "Show Full Transcript (1 turns)").click();
    const mLoad1 = env.decodedFrames(ws).find(
      (f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "loadTranscript",
    );
    assert.ok(mLoad1 && mLoad1.json.requestId);

    // Wrong requestId ignored.
    ws.simulateFrame(
      BRIDGE_UI_EVENT,
      JSON.stringify({
        event: "discussionTranscriptPage",
        discussionId: "disc-1",
        requestId: "wrong",
        fromIndex: 0,
        fromProseByteOffset: 0,
        totalTurns: 1,
        nextIndex: 1,
        nextProseByteOffset: 0,
        hasMore: false,
        turns: [{ turnNumber: 1, provider: "codex", role: "propose", verdict: "propose", prose: "WRONG" }],
      }),
    );
    assert.equal(discBody.querySelectorAll(".m-disc-turn-card").length, 0);

    // Correlated chunk 1 + chunk 2 reassemble cleanly.
    ws.simulateFrame(
      BRIDGE_UI_EVENT,
      JSON.stringify({
        event: "discussionTranscriptPage",
        discussionId: "disc-1",
        requestId: mLoad1.json.requestId,
        fromIndex: 0,
        fromProseByteOffset: 0,
        totalTurns: 1,
        nextIndex: 0,
        nextProseByteOffset: 6,
        hasMore: true,
        turns: [{ turnNumber: 1, provider: "codex", providerLabel: "Codex", role: "propose", verdict: "propose", prose: "Hello ", proseTruncated: true, proseByteOffset: 0 }],
      }),
    );
    ws.sent.length = 0;
    findButtonByText(discBody, "Load remaining prose").click();
    const mLoad2 = env.decodedFrames(ws).find(
      (f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "loadTranscript",
    );
    assert.ok(mLoad2);
    assert.equal(mLoad2.json.fromProseByteOffset, 6);

    ws.simulateFrame(
      BRIDGE_UI_EVENT,
      JSON.stringify({
        event: "discussionTranscriptPage",
        discussionId: "disc-1",
        requestId: mLoad2.json.requestId,
        fromIndex: 0,
        fromProseByteOffset: 6,
        totalTurns: 1,
        nextIndex: 1,
        nextProseByteOffset: 0,
        hasMore: false,
        turns: [{ turnNumber: 1, provider: "codex", providerLabel: "Codex", role: "propose", verdict: "propose", prose: "Mobile", proseTruncated: false, proseByteOffset: 6 }],
      }),
    );
    const turnCard = discBody.querySelector(".m-disc-turn-card");
    assert.ok(turnCard.textContent.includes("Hello Mobile"));

    // C2 + H7 + M3: Mobile handoff sheet binds rev 3, detects stale rev 4, refreshes, and
    // follows ONLY authoritative boundImplementerSessionId (ignoring unrelated same-provider sessions).
    const discBar = env.document.getElementById("mobile-discussion-bar");
    findButtonByText(discBar, "Hand off").click();
    const handoffSheet = env.document.getElementById("mobile-handoff-sheet");
    const handoffStale = env.document.getElementById("mobile-handoff-stale");
    const handoffRefresh = env.document.getElementById("mobile-handoff-refresh-btn");
    const handoffSubmit = env.document.getElementById("mobile-handoff-submit-btn");
    assert.equal(handoffSheet.hidden, false);
    assert.equal(handoffStale.hidden, true);

    ws.simulateFrame(
      BRIDGE_UI_EVENT,
      JSON.stringify({
        event: "discussionDetail",
        discussion: makeDetail({ id: "disc-1", summaryRevision: 4, handoffPromptPreview: "Mobile rev 4 prompt\n" }),
      }),
    );
    assert.equal(handoffStale.hidden, false);
    assert.equal(handoffSubmit.disabled, true);

    handoffRefresh.click();
    assert.equal(handoffStale.hidden, true);
    assert.equal(handoffSubmit.disabled, false);

    ws.sent.length = 0;
    handoffSubmit.click();
    const mHandoff = env.decodedFrames(ws).find(
      (f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "handoff",
    );
    assert.ok(mHandoff);
    assert.equal(mHandoff.json.discussionId, "disc-1");
    assert.equal(mHandoff.json.summaryRevision, 4);
    assert.equal(handoffSheet.hidden, false, "mobile handoff sheet must wait for server confirmation");

    // Unrelated newly spawned codex session must NOT hijack handoff selection!
    ws.simulateFrame(
      BRIDGE_PARENT_STATUS,
      JSON.stringify({
        type: "parent.status",
        trayKey: "anonymous:1",
        trayLabel: "tray 1",
        panes: [
          { trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "2", busy: false, focused: false, activeTray: true, agentSessionId: "agent-1" },
          { trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "3", busy: false, focused: false, activeTray: true, agentSessionId: "agent-unrelated" },
        ],
        agentQueue: {
          openDiscussionId: "disc-1",
          sessions: [
            { kind: "agent", id: "agent-1", provider: "codex", providerLabel: "Codex", trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "2", state: "idle", stateLabel: "Idle" },
            { kind: "agent", id: "agent-unrelated", provider: "codex", providerLabel: "Codex", trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "3", state: "working", stateLabel: "Working" },
            { kind: "discussion", id: "disc-1", topic: "Storage engine", state: "unread", stateLabel: "Unread", summaryRevision: 4, boundImplementerSessionId: null },
          ],
        },
      }),
    );
    assert.equal(handoffSheet.hidden, false, "unrelated same-provider session must not complete mobile handoff");

    // Correlated discussionHandoffResult confirms agent-bound-99, and parent.status selects it!
    ws.simulateFrame(
      BRIDGE_UI_EVENT,
      JSON.stringify({
        event: "discussionHandoffResult",
        requestId: mHandoff.json.requestId,
        discussionId: "disc-1",
        ok: true,
        sessionId: "agent-bound-99",
      }),
    );
    ws.simulateFrame(
      BRIDGE_PARENT_STATUS,
      JSON.stringify({
        type: "parent.status",
        trayKey: "anonymous:1",
        trayLabel: "tray 1",
        panes: [
          { trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "4", busy: false, focused: true, activeTray: true, agentSessionId: "agent-bound-99" },
        ],
        agentQueue: {
          openDiscussionId: "",
          pendingArchiveDiscussionId: "disc-1",
          pendingArchiveDiscussionGeneration: 9,
          sessions: [
            { kind: "agent", id: "agent-bound-99", provider: "codex", providerLabel: "Codex", trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "4", state: "working", stateLabel: "Working" },
            { kind: "discussion", id: "disc-1", topic: "Storage engine", state: "idle", stateLabel: "Idle", summaryRevision: 4, boundImplementerSessionId: "agent-bound-99" },
          ],
        },
      }),
    );
    assert.equal(handoffSheet.hidden, true);
    assert.equal(env.document.getElementById("mobile-discussion-view").hidden, true);
    assert.ok(env.document.getElementById("mobile-active-title").textContent.includes("Codex"));

    // H10: Mobile archive confirmation sends exact discussionId + confirmationGeneration.
    ws.sent.length = 0;
    env.document.getElementById("mobile-archive-yes").click();
    const mConfirm = env.decodedFrames(ws).find(
      (f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "confirmArchive",
    );
    assert.ok(mConfirm);
    assertJsonEqual(mConfirm.json, {
      action: "confirmArchive",
      discussionId: "disc-1",
      confirmationGeneration: 9,
      confirmed: true,
    });
  } finally {
    env.cleanup();
  }
}

// ---------------------------------------------------------------------------
// 4. Desktop Round 2 Hardening (R2-H1, R2-H5, R2-M2, R2-Section 8)
// ---------------------------------------------------------------------------
function testDesktopRound2Hardening() {
  const env = createBrowserEnv(BROWSER_HTML);
  try {
    vm.runInContext(
      `${BROWSER_DISCUSSION_JS}\nwindow.__createDiscussionController = createDiscussionController;`,
      env.ctx,
    );

    let activeOverlay = "worktreeManagement";
    const sentDiscussion = [];
    const controller = env.window.__createDiscussionController({
      getActiveOverlay: () => activeOverlay,
      getAgentQueue: () => ({}),
      sendDiscussionAction: (payload) => {
        sentDiscussion.push(payload);
        return true;
      },
      sendAgentAction: () => {},
      revealLedgerItem: () => {},
      armPendingDesktopClaim: () => {},
      focusActiveTerminal: () => {},
      onPanelStateChange: () => {},
    });

    // R2-Section 8: Unread discussion revealed when obscuring overlay closes MUST fire markSeen().
    controller.openDiscussion("disc-1");
    env.window.dispatchEvent(
      new FakeCustomEvent("moe-ui-event", {
        detail: { event: "discussionDetail", discussion: makeDetail({ id: "disc-1", state: "unread", summaryRevision: 6 }) },
      }),
    );
    assert.equal(sentDiscussion.filter((a) => a.action === "markSeen").length, 0, "obscured by overlay");

    activeOverlay = "none";
    controller.syncPanelVisibility();
    const seenAfterReveal = sentDiscussion.filter((a) => a.action === "markSeen");
    assert.equal(seenAfterReveal.length, 1);
    assert.equal(seenAfterReveal[0].discussionId, "disc-1");
    assert.equal(seenAfterReveal[0].summaryRevision, 6);

    // R2-H1: Draft isolation across broadcast switch + blocking send before new detail arrives.
    const nudgeInput = env.document.getElementById("discussion-nudge-input");
    const nudgeSendBtn = env.document.getElementById("discussion-nudge-send");
    nudgeInput.value = "Secret draft for disc-1";
    nudgeInput.dispatchEvent(new FakeEvent("input"));

    // Broadcast openDiscussion("disc-2") arrives before disc-2 detail!
    env.window.dispatchEvent(
      new FakeCustomEvent("moe-ui-event", {
        detail: { event: "openDiscussion", discussionId: "disc-2" },
      }),
    );
    assert.equal(nudgeInput.value, "", "disc-1 draft must NOT bleed into disc-2");

    // Trying to send before disc-2 detail arrives must be blocked!
    nudgeInput.value = "Wait for load";
    nudgeInput.dispatchEvent(new FakeEvent("input"));
    sentDiscussion.length = 0;
    nudgeSendBtn.click();
    assert.equal(sentDiscussion.filter((a) => a.action === "nudge").length, 0);
    assert.equal(env.document.getElementById("discussion-composer-notice").hidden, false);

    // Deliver disc-2 detail -> now nudge sends to disc-2!
    env.window.dispatchEvent(
      new FakeCustomEvent("moe-ui-event", {
        detail: { event: "discussionDetail", discussion: makeDetail({ id: "disc-2", summaryRevision: 2, turnCount: 1 }) },
      }),
    );
    sentDiscussion.length = 0;
    nudgeSendBtn.click();
    const disc2Nudges = sentDiscussion.filter((a) => a.action === "nudge");
    assert.equal(disc2Nudges.length, 1);
    assert.equal(disc2Nudges[0].discussionId, "disc-2");
    assert.equal(disc2Nudges[0].message, "Wait for load");
    env.window.dispatchEvent(
      new FakeCustomEvent("moe-ui-event", {
        detail: {
          event: "discussionNudgeResult",
          requestId: disc2Nudges[0].requestId,
          discussionId: "disc-2",
          ok: true,
        },
      }),
    );

    // Returning to disc-1 restores disc-1's preserved draft!
    controller.openDiscussion("disc-1");
    assert.equal(nudgeInput.value, "Secret draft for disc-1");
    nudgeInput.value = "";
    nudgeInput.dispatchEvent(new FakeEvent("input"));
    env.window.dispatchEvent(
      new FakeCustomEvent("moe-ui-event", {
        detail: { event: "discussionDetail", discussion: makeDetail({ id: "disc-1", summaryRevision: 6, turnCount: 2 }) },
      }),
    );

    // R2-H5: Empty custom decision answer ("Answer in nudge") with empty textarea must NOT emit nudge
    // or synthesize filler text, and must stay open when paired with a predefined option!
    const bodyEl = env.document.getElementById("discussion-body");
    const customBtns = bodyEl.querySelectorAll("button").filter((b) => b.textContent.trim() === "Answer in nudge");
    assert.ok(customBtns.length >= 3);
    // Last "Answer in nudge" button belongs to optionless decision u2.
    customBtns[customBtns.length - 1].click();
    sentDiscussion.length = 0;
    nudgeSendBtn.click();
    assert.equal(sentDiscussion.filter((a) => a.action === "nudge").length, 0, "empty custom answer must emit zero nudges");
    assert.equal(env.document.getElementById("discussion-composer-chips").hidden, false, "u2 must remain selected");

    // Pair predefined u1="JSONL" with custom u2 (still empty textarea) -> emits ONLY u1 and keeps u2 open!
    findButtonByText(bodyEl, "JSONL").click();
    sentDiscussion.length = 0;
    nudgeSendBtn.click();
    const mixedNudges = sentDiscussion.filter((a) => a.action === "nudge");
    assert.equal(mixedNudges.length, 1);
    const mixedReq = mixedNudges[0].requestId;
    assertJsonEqual(mixedNudges[0], {
      action: "nudge",
      discussionId: "disc-1",
      message: "",
      answeredDecisionIds: ["u1"],
      selectedOptions: [{ decisionId: "u1", optionIndex: 1 }],
      requestId: mixedReq,
    });
    env.window.dispatchEvent(
      new FakeCustomEvent("moe-ui-event", {
        detail: {
          event: "discussionNudgeResult",
          requestId: mixedReq,
          discussionId: "disc-1",
          ok: true,
        },
      }),
    );
    assert.equal(env.document.getElementById("discussion-composer-chips").hidden, false, "unanswered u2 must stay selected");
    assert.ok(env.document.getElementById("discussion-composer-chips").textContent.includes("u2"));

    // R2-M2: Cursor mismatch rejected; interrupted later-page retries on reconnect; collapsed refresh fetches new turns.
    sentDiscussion.length = 0;
    env.document.getElementById("discussion-transcript-toggle").click();
    const p1Req = sentDiscussion.find((a) => a.action === "loadTranscript");
    assert.ok(p1Req);

    // Matching requestId but MISMATCHED fromIndex -> rejected!
    env.window.dispatchEvent(
      new FakeCustomEvent("moe-ui-event", {
        detail: {
          event: "discussionTranscriptPage",
          discussionId: "disc-1",
          requestId: p1Req.requestId,
          fromIndex: 5,
          fromProseByteOffset: 0,
          totalTurns: 2,
          nextIndex: 6,
          nextProseByteOffset: 0,
          hasMore: false,
          turns: [{ turnNumber: 6, provider: "codex", role: "propose", verdict: "propose", prose: "MISMATCH" }],
        },
      }),
    );
    assert.equal(bodyEl.querySelectorAll(".disc-turn-card").length, 0, "cursor mismatch must be rejected");

    // Valid page 1 (Turn 1 of 2, hasMore: true).
    env.window.dispatchEvent(
      new FakeCustomEvent("moe-ui-event", {
        detail: {
          event: "discussionTranscriptPage",
          discussionId: "disc-1",
          requestId: p1Req.requestId,
          fromIndex: 0,
          fromProseByteOffset: 0,
          totalTurns: 2,
          nextIndex: 1,
          nextProseByteOffset: 0,
          hasMore: true,
          turns: [{ turnNumber: 1, provider: "antigravity", providerLabel: "Agy", role: "propose", verdict: "propose", prose: "T1" }],
        },
      }),
    );
    assert.equal(bodyEl.querySelectorAll(".disc-turn-card").length, 1);

    // Request page 2, interrupt with socket close BEFORE response -> reconnect retries page 2 (fromIndex: 1)!
    sentDiscussion.length = 0;
    findButtonByText(bodyEl, "Load more turns (1/2)").click();
    const p2Req = sentDiscussion.find((a) => a.action === "loadTranscript");
    assert.ok(p2Req && p2Req.fromIndex === 1);

    controller.onSocketClose();
    sentDiscussion.length = 0;
    controller.onSocketOpen();
    const retryP2 = sentDiscussion.find((a) => a.action === "loadTranscript");
    assert.ok(retryP2, "interrupted page 2 must retry on socket open");
    assert.equal(retryP2.fromIndex, 1);

    // Deliver page 2 (Turn 2 of 2).
    env.window.dispatchEvent(
      new FakeCustomEvent("moe-ui-event", {
        detail: {
          event: "discussionTranscriptPage",
          discussionId: "disc-1",
          requestId: retryP2.requestId,
          fromIndex: 1,
          fromProseByteOffset: 0,
          totalTurns: 2,
          nextIndex: 2,
          nextProseByteOffset: 0,
          hasMore: false,
          turns: [{ turnNumber: 2, provider: "codex", providerLabel: "Codex", role: "critique", verdict: "agree", prose: "T2" }],
        },
      }),
    );
    assert.equal(bodyEl.querySelectorAll(".disc-turn-card").length, 2);

    // Collapse transcript, receive detail with turnCount=3, re-expand -> MUST fetch Turn 3 (fromIndex: 2)!
    env.document.getElementById("discussion-transcript-toggle").click();
    env.window.dispatchEvent(
      new FakeCustomEvent("moe-ui-event", {
        detail: { event: "discussionDetail", discussion: makeDetail({ id: "disc-1", summaryRevision: 7, turnCount: 3 }) },
      }),
    );
    sentDiscussion.length = 0;
    env.document.getElementById("discussion-transcript-toggle").click();
    const collapsedRefreshReq = sentDiscussion.find((a) => a.action === "loadTranscript");
    assert.ok(collapsedRefreshReq, "re-expanding after new turns arrived while collapsed must fetch next page");
    assert.equal(collapsedRefreshReq.fromIndex, 2);
  } finally {
    env.cleanup();
  }
}

// ---------------------------------------------------------------------------
// 5. Mobile Round 2 Hardening (R2-H1, R2-H2, R2-H3, R2-H5, R2-M2, R2-Section 8)
// ---------------------------------------------------------------------------
function testMobileRound2Hardening() {
  const env = createBrowserEnv(MOBILE_HTML);
  try {
    vm.runInContext(MOBILE_JS, env.ctx);
    const ws = env.sockets[0];
    ws.simulateOpen();

    ws.simulateFrame(
      BRIDGE_PARENT_STATUS,
      JSON.stringify({
        type: "parent.status",
        trayKey: "anonymous:1",
        trayLabel: "tray 1",
        panes: [
          { trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "1", busy: false, focused: true, activeTray: true, agentSessionId: "agent-1" },
        ],
        agentQueue: {
          openDiscussionId: "disc-1",
          sessions: [
            { kind: "agent", id: "agent-1", provider: "codex", providerLabel: "Codex", trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "1", state: "idle", stateLabel: "Idle" },
            { kind: "discussion", id: "disc-1", topic: "Storage engine", state: "unread", stateLabel: "Unread", summaryRevision: 3, turnCount: 2 },
            { kind: "discussion", id: "disc-2", topic: "Auth overhaul", state: "unread", stateLabel: "Unread", summaryRevision: 5, turnCount: 1 },
          ],
        },
      }),
    );

    // Deliver disc-1 detail with dissent alternative + decision recommendation (R2-Section 8).
    ws.simulateFrame(
      BRIDGE_UI_EVENT,
      JSON.stringify({
        event: "discussionDetail",
        discussion: makeDetail({
          id: "disc-1",
          summaryRevision: 3,
          turnCount: 2,
          points: [
            {
              pointId: "p1",
              title: "Storage format",
              revision: 1,
              consensus: "controversial",
              consensusLabel: "Controversial",
              recommendation: "JSONL",
              stances: [
                {
                  provider: "codex",
                  providerLabel: "Codex",
                  stance: "dissent",
                  stanceLabel: "Dissent",
                  rationale: "Needs indexing",
                  alternative: "SQLite WAL",
                  turnNumber: 2,
                },
              ],
            },
          ],
        }),
      }),
    );

    const discBody = env.document.getElementById("mobile-discussion-body");
    assert.ok(discBody.textContent.includes("Alternative: SQLite WAL"), "mobile must render stance alternative");
    assert.ok(discBody.textContent.includes("Recommended: JSONL"), "mobile must render decision recommendation");

    // R2-H1: Mobile draft isolation across broadcast openDiscussion + detail-load guard.
    const composeForm = env.document.getElementById("mobile-compose-form");
    const composeInput = env.document.getElementById("mobile-compose-input");
    composeInput.value = "Mobile draft for disc-1";
    composeInput.dispatchEvent(new FakeEvent("input"));

    ws.simulateFrame(BRIDGE_UI_EVENT, JSON.stringify({ event: "openDiscussion", discussionId: "disc-2" }));
    assert.equal(composeInput.value, "", "mobile disc-1 draft must not leak into disc-2");

    // Submitting before disc-2 detail arrives is blocked.
    composeInput.value = "Premature mobile nudge";
    composeInput.dispatchEvent(new FakeEvent("input"));
    ws.sent.length = 0;
    composeForm.dispatchEvent(new FakeEvent("submit", { bubbles: true, cancelable: true }));
    assert.equal(
      env.decodedFrames(ws).filter((f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "nudge").length,
      0,
    );

    // Deliver disc-2 detail -> send works; switching back restores disc-1 draft.
    ws.simulateFrame(
      BRIDGE_UI_EVENT,
      JSON.stringify({
        event: "discussionDetail",
        discussion: makeDetail({ id: "disc-2", topic: "Auth overhaul", summaryRevision: 5, turnCount: 1 }),
      }),
    );
    ws.sent.length = 0;
    composeForm.dispatchEvent(new FakeEvent("submit", { bubbles: true, cancelable: true }));
    const mDisc2Nudges = env.decodedFrames(ws).filter(
      (f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "nudge",
    );
    assert.equal(mDisc2Nudges.length, 1);
    assert.equal(mDisc2Nudges[0].json.discussionId, "disc-2");
    ws.simulateFrame(
      BRIDGE_UI_EVENT,
      JSON.stringify({
        event: "discussionNudgeResult",
        requestId: mDisc2Nudges[0].json.requestId,
        discussionId: "disc-2",
        ok: true,
      }),
    );

    // R9-H1: Broadcast openDiscussion keeps composer empty; explicit local selection restores saved draft!
    ws.simulateFrame(BRIDGE_UI_EVENT, JSON.stringify({ event: "openDiscussion", discussionId: "disc-1" }));
    assert.equal(composeInput.value, "", "broadcast openDiscussion must not auto-restore saved draft");
    selectMobileQueueItem(env, "Storage engine");
    assert.equal(composeInput.value, "Mobile draft for disc-1");
    composeInput.value = "";
    composeInput.dispatchEvent(new FakeEvent("input"));
    ws.simulateFrame(
      BRIDGE_UI_EVENT,
      JSON.stringify({
        event: "discussionDetail",
        discussion: makeDetail({ id: "disc-1", summaryRevision: 3, turnCount: 2 }),
      }),
    );

    // R2-H5: Empty custom decision answer on mobile must NOT emit nudge or close u2.
    const mCustomBtns = discBody.querySelectorAll("button").filter((b) => b.textContent.trim() === "Answer in nudge");
    assert.ok(mCustomBtns.length >= 3);
    // Last "Answer in nudge" button belongs to optionless decision u2.
    mCustomBtns[mCustomBtns.length - 1].click();
    ws.sent.length = 0;
    composeForm.dispatchEvent(new FakeEvent("submit", { bubbles: true, cancelable: true }));
    assert.equal(
      env.decodedFrames(ws).filter((f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "nudge").length,
      0,
    );
    assert.equal(env.document.getElementById("mobile-discussion-chips").hidden, false);

    // Pair u1="JSONL" with empty custom u2 -> emits ONLY u1 and keeps u2 chip open.
    findButtonByText(discBody, "JSONL").click();
    ws.sent.length = 0;
    composeForm.dispatchEvent(new FakeEvent("submit", { bubbles: true, cancelable: true }));
    const mMixed = env.decodedFrames(ws).filter(
      (f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "nudge",
    );
    assert.equal(mMixed.length, 1);
    const mMixedReq = mMixed[0].json.requestId;
    assertJsonEqual(mMixed[0].json, {
      action: "nudge",
      discussionId: "disc-1",
      message: "",
      answeredDecisionIds: ["u1"],
      selectedOptions: [{ decisionId: "u1", optionIndex: 1 }],
      requestId: mMixedReq,
    });
    ws.simulateFrame(
      BRIDGE_UI_EVENT,
      JSON.stringify({
        event: "discussionNudgeResult",
        requestId: mMixedReq,
        discussionId: "disc-1",
        ok: true,
      }),
    );
    assert.equal(env.document.getElementById("mobile-discussion-chips").hidden, false);
    assert.ok(env.document.getElementById("mobile-discussion-chips").textContent.includes("u2"));

    // R2-M2: Mobile cursor mismatch, later-page reconnect retry, and collapsed turn refresh.
    ws.sent.length = 0;
    findButtonByText(discBody, "Show Full Transcript (2 turns)").click();
    const mp1 = env.decodedFrames(ws).find(
      (f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "loadTranscript",
    );
    assert.ok(mp1);
    ws.simulateFrame(
      BRIDGE_UI_EVENT,
      JSON.stringify({
        event: "discussionTranscriptPage",
        discussionId: "disc-1",
        requestId: mp1.json.requestId,
        fromIndex: 3,
        fromProseByteOffset: 0,
        totalTurns: 2,
        nextIndex: 4,
        nextProseByteOffset: 0,
        hasMore: false,
        turns: [{ turnNumber: 4, provider: "codex", role: "propose", verdict: "propose", prose: "BAD" }],
      }),
    );
    assert.equal(discBody.querySelectorAll(".m-disc-turn-card").length, 0);

    ws.simulateFrame(
      BRIDGE_UI_EVENT,
      JSON.stringify({
        event: "discussionTranscriptPage",
        discussionId: "disc-1",
        requestId: mp1.json.requestId,
        fromIndex: 0,
        fromProseByteOffset: 0,
        totalTurns: 2,
        nextIndex: 1,
        nextProseByteOffset: 0,
        hasMore: true,
        turns: [{ turnNumber: 1, provider: "antigravity", providerLabel: "Agy", role: "propose", verdict: "propose", prose: "MT1" }],
      }),
    );
    ws.sent.length = 0;
    findButtonByText(discBody, "Load more turns").click();
    assert.equal(
      env.decodedFrames(ws).filter((f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "loadTranscript")[0].json.fromIndex,
      1,
    );
  } finally {
    env.cleanup();
  }
}

async function testMobileRound2HandoffArchiveAndReconnect() {
  const env = createBrowserEnv(MOBILE_HTML);
  try {
    vm.runInContext(MOBILE_JS, env.ctx);
    let ws = env.sockets[0];
    ws.simulateOpen();

    ws.simulateFrame(
      BRIDGE_PARENT_STATUS,
      JSON.stringify({
        type: "parent.status",
        trayKey: "anonymous:1",
        trayLabel: "tray 1",
        panes: [
          { trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "1", busy: false, focused: true, activeTray: true, agentSessionId: "agent-1" },
        ],
        agentQueue: {
          openDiscussionId: "disc-1",
          pendingArchiveDiscussionId: "disc-1",
          pendingArchiveDiscussionGeneration: 4,
          pendingArchiveDiscussionTopic: "Storage engine",
          sessions: [
            { kind: "agent", id: "agent-1", provider: "codex", providerLabel: "Codex", trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "1", state: "idle", stateLabel: "Idle" },
            { kind: "discussion", id: "disc-1", topic: "Storage engine", state: "unread", stateLabel: "Unread", summaryRevision: 3, turnCount: 2 },
          ],
        },
      }),
    );

    // R2-H2: Mobile archive confirm displays topic + guards silent replacement (disc-1 gen 4 -> disc-2 gen 5).
    env.document.getElementById("mobile-queue-btn").click();
    const archText = env.document.getElementById("mobile-archive-confirm-text");
    assert.ok(archText.textContent.includes("Storage engine") && archText.textContent.includes("disc-1"));

    ws.simulateFrame(
      BRIDGE_PARENT_STATUS,
      JSON.stringify({
        type: "parent.status",
        trayKey: "anonymous:1",
        trayLabel: "tray 1",
        panes: [
          { trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "1", busy: false, focused: true, activeTray: true, agentSessionId: "agent-1" },
        ],
        agentQueue: {
          openDiscussionId: "disc-1",
          pendingArchiveDiscussionId: "disc-2",
          pendingArchiveDiscussionGeneration: 5,
          pendingArchiveDiscussionTopic: "Auth overhaul",
          sessions: [
            { kind: "agent", id: "agent-1", provider: "codex", providerLabel: "Codex", trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "1", state: "idle", stateLabel: "Idle" },
            { kind: "discussion", id: "disc-1", topic: "Storage engine", state: "unread", stateLabel: "Unread", summaryRevision: 3, turnCount: 2 },
          ],
        },
      }),
    );
    assert.ok(archText.textContent.includes("Auth overhaul") && archText.textContent.includes("disc-2"));
    assert.ok(archText.textContent.includes("changed"));

    ws.sent.length = 0;
    env.document.getElementById("mobile-archive-yes").click();
    assert.equal(
      env.decodedFrames(ws).filter((f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "confirmArchive").length,
      0,
      "first mobile tap after archive target replacement must re-arm",
    );
    env.document.getElementById("mobile-archive-yes").click();
    const mArchConfirmed = env.decodedFrames(ws).filter(
      (f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "confirmArchive",
    );
    assert.equal(mArchConfirmed.length, 1);
    assertJsonEqual(mArchConfirmed[0].json, {
      action: "confirmArchive",
      discussionId: "disc-2",
      confirmationGeneration: 5,
      confirmed: true,
    });
    env.document.getElementById("mobile-queue-close-btn").click();

    // Deliver disc-1 detail and test R2-M2 later-page reconnect + collapsed refresh on real reconnect timer!
    ws.simulateFrame(
      BRIDGE_UI_EVENT,
      JSON.stringify({
        event: "discussionDetail",
        discussion: makeDetail({ id: "disc-1", summaryRevision: 3, turnCount: 2 }),
      }),
    );
    const discBody = env.document.getElementById("mobile-discussion-body");
    ws.sent.length = 0;
    findButtonByText(discBody, "Show Full Transcript (2 turns)").click();
    const mp1 = env.decodedFrames(ws).find(
      (f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "loadTranscript",
    );
    ws.simulateFrame(
      BRIDGE_UI_EVENT,
      JSON.stringify({
        event: "discussionTranscriptPage",
        discussionId: "disc-1",
        requestId: mp1.json.requestId,
        fromIndex: 0,
        fromProseByteOffset: 0,
        totalTurns: 2,
        nextIndex: 1,
        nextProseByteOffset: 0,
        hasMore: true,
        turns: [{ turnNumber: 1, provider: "antigravity", providerLabel: "Agy", role: "propose", verdict: "propose", prose: "MT1" }],
      }),
    );
    findButtonByText(discBody, "Load more turns").click();

    // Interrupt page 2 with close, await reconnect socket, open it -> must retry fromIndex: 1!
    const prevSocketCount = env.sockets.length;
    ws.simulateClose();
    for (let i = 0; i < 20 && env.sockets.length === prevSocketCount; ++i) {
      await new Promise((resolve) => setTimeout(resolve, 15));
    }
    assert.ok(env.sockets.length > prevSocketCount, "mobile should open reconnect socket");
    ws = env.sockets[env.sockets.length - 1];
    ws.simulateOpen();
    const retryPage2 = env.decodedFrames(ws).find(
      (f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "loadTranscript",
    );
    assert.ok(retryPage2, "mobile must retry interrupted page 2 after reconnect");
    assert.equal(retryPage2.json.fromIndex, 1);

    // Deliver page 2, collapse, receive turnCount=3, re-expand -> fetches fromIndex: 2!
    ws.simulateFrame(
      BRIDGE_UI_EVENT,
      JSON.stringify({
        event: "discussionTranscriptPage",
        discussionId: "disc-1",
        requestId: retryPage2.json.requestId,
        fromIndex: 1,
        fromProseByteOffset: 0,
        totalTurns: 2,
        nextIndex: 2,
        nextProseByteOffset: 0,
        hasMore: false,
        turns: [{ turnNumber: 2, provider: "codex", providerLabel: "Codex", role: "critique", verdict: "agree", prose: "MT2" }],
      }),
    );
    findButtonByText(discBody, "Hide Full Transcript (2 turns)").click();
    ws.simulateFrame(
      BRIDGE_UI_EVENT,
      JSON.stringify({
        event: "discussionDetail",
        discussion: makeDetail({ id: "disc-1", summaryRevision: 4, turnCount: 3 }),
      }),
    );
    ws.sent.length = 0;
    findButtonByText(discBody, "Show Full Transcript (3 turns)").click();
    const mCollapsedRefresh = env.decodedFrames(ws).find(
      (f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "loadTranscript",
    );
    assert.ok(mCollapsedRefresh, "mobile re-expand after new turns arrived must fetch next page");
    assert.equal(mCollapsedRefresh.json.fromIndex, 2);

    // R2-H3: Mobile handoff rejection preserves sheet & edited prompt, and detail/handoffResult
    // arriving BEFORE parent.status STILL transitions cleanly once parent.status arrives!
    const discBar = env.document.getElementById("mobile-discussion-bar");
    findButtonByText(discBar, "Hand off").click();
    const handoffSheet = env.document.getElementById("mobile-handoff-sheet");
    const handoffPrompt = env.document.getElementById("mobile-handoff-prompt");
    const handoffSubmit = env.document.getElementById("mobile-handoff-submit-btn");
    assert.equal(handoffSheet.hidden, false);
    handoffPrompt.value = "Edited mobile prompt\n";

    ws.sent.length = 0;
    handoffSubmit.click();
    const mh1 = env.decodedFrames(ws).find(
      (f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "handoff",
    );
    assert.ok(mh1 && typeof mh1.json.requestId === "string" && mh1.json.requestId.startsWith("mho-"));

    // Server rejects handoff -> sheet stays open, prompt preserved, button re-enabled, error shown!
    ws.simulateFrame(
      BRIDGE_UI_EVENT,
      JSON.stringify({
        event: "discussionHandoffResult",
        requestId: mh1.json.requestId,
        discussionId: "disc-1",
        ok: false,
        error: "Directory not accessible",
      }),
    );
    assert.equal(handoffSheet.hidden, false);
    assert.equal(handoffPrompt.value, "Edited mobile prompt\n");
    assert.equal(handoffSubmit.disabled, false);
    assert.ok(env.document.getElementById("mobile-notice-bar").textContent.includes("Directory not accessible"));

    // Re-submit handoff -> discussionHandoffResult + discussionDetail arrive BEFORE parent.status has agent-order2!
    ws.sent.length = 0;
    handoffSubmit.click();
    const mh2 = env.decodedFrames(ws).find(
      (f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "handoff",
    );
    assert.ok(mh2 && mh2.json.requestId !== mh1.json.requestId);

    ws.simulateFrame(
      BRIDGE_UI_EVENT,
      JSON.stringify({
        event: "discussionHandoffResult",
        requestId: mh2.json.requestId,
        discussionId: "disc-1",
        ok: true,
        sessionId: "agent-order2",
      }),
    );
    ws.simulateFrame(
      BRIDGE_UI_EVENT,
      JSON.stringify({
        event: "discussionDetail",
        discussion: makeDetail({ id: "disc-1", summaryRevision: 4, boundImplementerSessionId: "agent-order2" }),
      }),
    );
    assert.equal(handoffSheet.hidden, true);
    // Still viewing disc-1 briefly because agent-order2 is not in parent.status yet!
    assert.equal(env.document.getElementById("mobile-discussion-view").hidden, false);

    // Now parent.status arrives WITH agent-order2 -> mobile MUST transition automatically!
    ws.simulateFrame(
      BRIDGE_PARENT_STATUS,
      JSON.stringify({
        type: "parent.status",
        trayKey: "anonymous:1",
        trayLabel: "tray 1",
        panes: [
          { trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "1", busy: false, focused: false, activeTray: true, agentSessionId: "agent-1" },
          { trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "5", busy: false, focused: true, activeTray: true, agentSessionId: "agent-order2" },
        ],
        agentQueue: {
          openDiscussionId: "",
          sessions: [
            { kind: "agent", id: "agent-1", provider: "codex", providerLabel: "Codex", trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "1", state: "idle", stateLabel: "Idle" },
            { kind: "agent", id: "agent-order2", provider: "antigravity", providerLabel: "Agy", trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "5", state: "working", stateLabel: "Working" },
            { kind: "discussion", id: "disc-1", topic: "Storage engine", state: "idle", stateLabel: "Idle", summaryRevision: 4, boundImplementerSessionId: "agent-order2" },
          ],
        },
      }),
    );
    assert.equal(env.document.getElementById("mobile-discussion-view").hidden, true, "mobile must switch to implementer once parent.status arrives");
    assert.ok(env.document.getElementById("mobile-active-title").textContent.includes("Agy"));

    // R2-Section 8: Archiving the selected discussion removes it from status.agentQueue.sessions ->
    // mobile reconciles selectedDiscussionId instead of stranding on a dead archived view!
    ws.simulateFrame(BRIDGE_UI_EVENT, JSON.stringify({ event: "openDiscussion", discussionId: "disc-1" }));
    assert.equal(env.document.getElementById("mobile-discussion-view").hidden, false);

    ws.simulateFrame(
      BRIDGE_PARENT_STATUS,
      JSON.stringify({
        type: "parent.status",
        trayKey: "anonymous:1",
        trayLabel: "tray 1",
        panes: [
          { trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "5", busy: false, focused: true, activeTray: true, agentSessionId: "agent-order2" },
        ],
        agentQueue: {
          openDiscussionId: "",
          sessions: [
            { kind: "agent", id: "agent-order2", provider: "antigravity", providerLabel: "Agy", trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "5", state: "working", stateLabel: "Working" },
          ],
        },
      }),
    );
    assert.equal(env.document.getElementById("mobile-discussion-view").hidden, true, "archived/removed discussion must clear cleanly on mobile");
  } finally {
    env.cleanup();
  }
}

// ---------------------------------------------------------------------------
// 6. Round 3 Hardening (R3-H1, R3-H2, R3-H3, R3-H7, R3-H8, R3-M2, R3-M5, S8)
// ---------------------------------------------------------------------------
async function testDesktopAndMobileRound3Hardening() {
  const BROWSER_AGENT_ACTION = "B";

  // --- Part A: Desktop R3-H2, R3-H7, R3-H8, R3-M2, R3-M5 ---
  {
    const env = createBrowserEnv(BROWSER_HTML);
    try {
      vm.runInContext(BROWSER_CLIENT_JS, env.ctx);
      await new Promise((resolve) => setImmediate(resolve));
      const ws = env.sockets[0];
      ws.simulateOpen();

      // Open disc-1 with summaryTruncated=true and stale historical approvedHandoffPrompt (rev 4 vs rev 6).
      ws.simulateFrame(
        BRIDGE_PARENT_STATUS,
        JSON.stringify({
          type: "parent.status",
          trayKey: "anonymous:1",
          trayLabel: "tray 1",
          overlay: "none",
          paneMode: "none",
          agentQueue: {
            openDiscussionId: "disc-1",
            sessions: [
              { kind: "discussion", id: "disc-1", topic: "Storage engine", state: "unread", stateLabel: "Unread", summaryRevision: 6, turnCount: 4 },
            ],
          },
        }),
      );
      ws.simulateFrame(
        BRIDGE_UI_EVENT,
        JSON.stringify({
          event: "discussionDetail",
          discussion: makeDetail({
            id: "disc-1",
            summaryRevision: 6,
            handoffSummaryRevision: 4,
            approvedHandoffPrompt: "STALE REV 4 PROMPT",
            handoffPromptPreview: "FRESH REV 6 PREVIEW\n",
            summaryTruncated: true,
          }),
        }),
      );

      // R3-M2: summaryTruncated banner visible on desktop.
      assert.ok(
        env.document.getElementById("discussion-status-banner").textContent.includes(
          "Summary compacted for transport; open transcript for full detail",
        ),
        "desktop banner must show transport compaction warning when summaryTruncated is true",
      );

      // R3-M5: historical approvedHandoffPrompt from rev 4 must NOT override fresh rev 6 preview!
      const headerActions = env.document.getElementById("discussion-header-actions");
      findButtonByText(headerActions, "Hand off").click();
      const handoffDialog = env.document.getElementById("discussion-handoff-dialog");
      const handoffPrompt = env.document.getElementById("discussion-handoff-prompt");
      const handoffSubmit = env.document.getElementById("discussion-handoff-submit");
      const handoffError = env.document.getElementById("discussion-handoff-error");
      assert.equal(handoffDialog.open, true);
      assert.equal(handoffPrompt.value, "FRESH REV 6 PREVIEW\n");

      // R3-H2: Competing binding in discussionDetail AND parent.status MUST NOT close desktop handoff dialog
      // or hide a correlated discussionHandoffResult(ok=false)!
      handoffPrompt.value = "My desktop edited prompt\n";
      ws.sent.length = 0;
      handoffSubmit.click();
      const hFrame = env.decodedFrames(ws).find(
        (f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "handoff",
      );
      assert.ok(hFrame && hFrame.json.requestId);
      assert.equal(handoffSubmit.disabled, true);

      ws.simulateFrame(
        BRIDGE_UI_EVENT,
        JSON.stringify({
          event: "discussionDetail",
          discussion: makeDetail({
            id: "disc-1",
            summaryRevision: 6,
            boundImplementerSessionId: "agent-competing-1",
          }),
        }),
      );
      ws.simulateFrame(
        BRIDGE_PARENT_STATUS,
        JSON.stringify({
          type: "parent.status",
          trayKey: "anonymous:1",
          trayLabel: "tray 1",
          overlay: "none",
          paneMode: "none",
          agentQueue: {
            openDiscussionId: "disc-1",
            sessions: [
              { kind: "discussion", id: "disc-1", topic: "Storage engine", state: "idle", stateLabel: "Idle", summaryRevision: 6, boundImplementerSessionId: "agent-competing-1" },
            ],
          },
        }),
      );
      assert.equal(handoffDialog.open, true, "competing binding must not close desktop handoff dialog");
      assert.equal(handoffSubmit.disabled, true);
      assert.equal(handoffPrompt.value, "My desktop edited prompt\n");

      ws.simulateFrame(
        BRIDGE_UI_EVENT,
        JSON.stringify({
          event: "discussionHandoffResult",
          requestId: hFrame.json.requestId,
          discussionId: "disc-1",
          ok: false,
          error: "Implementer already replaced by another client",
        }),
      );
      assert.equal(handoffDialog.open, true);
      assert.equal(handoffSubmit.disabled, false);
      assert.equal(handoffPrompt.value, "My desktop edited prompt\n");
      assert.equal(handoffError.textContent, "Implementer already replaced by another client");
      env.document.getElementById("discussion-handoff-cancel").click();
      assert.equal(handoffDialog.open, false);

      // R3-M5: Matching handoffSummaryRevision === summaryRevision DOES prefill approvedHandoffPrompt!
      ws.simulateFrame(
        BRIDGE_UI_EVENT,
        JSON.stringify({
          event: "discussionDetail",
          discussion: makeDetail({
            id: "disc-1",
            summaryRevision: 6,
            handoffSummaryRevision: 6,
            approvedHandoffPrompt: "APPROVED REV 6 PROMPT",
            handoffPromptPreview: "FRESH REV 6 PREVIEW\n",
          }),
        }),
      );
      findButtonByText(headerActions, "Hand off").click();
      assert.equal(handoffPrompt.value, "APPROVED REV 6 PROMPT");
      env.document.getElementById("discussion-handoff-cancel").click();

      // R3-H7: Rejected nudge AND disconnect during pending nudge preserve desktop draft & decision chips!
      const bodyEl = env.document.getElementById("discussion-body");
      const nudgeInput = env.document.getElementById("discussion-nudge-input");
      const nudgeSendBtn = env.document.getElementById("discussion-nudge-send");
      const noticeEl = env.document.getElementById("discussion-composer-notice");
      const chipsEl = env.document.getElementById("discussion-composer-chips");

      findButtonByText(bodyEl, "JSONL").click();
      nudgeInput.value = "Critical desktop nudge";
      nudgeInput.dispatchEvent(new FakeEvent("input"));
      ws.sent.length = 0;
      nudgeSendBtn.click();
      const nFrame1 = env.decodedFrames(ws).find(
        (f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "nudge",
      );
      assert.ok(nFrame1 && nFrame1.json.requestId);
      assert.equal(nudgeSendBtn.disabled, true);
      assert.equal(nudgeInput.value, "Critical desktop nudge");
      assert.equal(chipsEl.hidden, false);

      ws.simulateFrame(
        BRIDGE_UI_EVENT,
        JSON.stringify({
          event: "discussionNudgeResult",
          requestId: nFrame1.json.requestId,
          discussionId: "disc-1",
          ok: false,
          error: "Disk full; failed to persist nudge",
        }),
      );
      assert.equal(nudgeSendBtn.disabled, false);
      assert.equal(nudgeInput.value, "Critical desktop nudge", "rejected nudge must preserve draft");
      assert.equal(chipsEl.hidden, false, "rejected nudge must preserve decision chips");
      assert.ok(noticeEl.textContent.includes("Disk full"));

      // Re-submit and close socket before confirmation -> draft & chips stay preserved!
      ws.sent.length = 0;
      nudgeSendBtn.click();
      assert.equal(nudgeSendBtn.disabled, true);
      ws.simulateClose();
      assert.equal(nudgeSendBtn.disabled, false);
      assert.equal(nudgeInput.value, "Critical desktop nudge", "disconnect must preserve pending nudge draft");
      assert.equal(chipsEl.hidden, false, "disconnect must preserve pending decision chips");
      assert.ok(noticeEl.textContent.includes("Disconnected"));
      ws.readyState = env.ctx.WebSocket.OPEN;

      // R3-H8: Desktop archive clear-and-rearm guard (Pending A -> none -> Pending B) AND agent generation binding!
      ws.simulateFrame(
        BRIDGE_PARENT_STATUS,
        JSON.stringify({
          type: "parent.status",
          trayKey: "anonymous:1",
          trayLabel: "tray 1",
          overlay: "none",
          paneMode: "none",
          agentQueue: {
            openDiscussionId: "disc-1",
            pendingArchiveDiscussionId: "disc-1",
            pendingArchiveDiscussionGeneration: 10,
            pendingArchiveDiscussionTopic: "First topic",
            sessions: [],
          },
        }),
      );
      // Another client cancels/clears pending archive -> status has NO pending archive.
      ws.simulateFrame(
        BRIDGE_PARENT_STATUS,
        JSON.stringify({
          type: "parent.status",
          trayKey: "anonymous:1",
          trayLabel: "tray 1",
          overlay: "none",
          paneMode: "none",
          agentQueue: {
            openDiscussionId: "disc-1",
            sessions: [],
          },
        }),
      );
      // Another client immediately arms a DIFFERENT discussion B!
      ws.simulateFrame(
        BRIDGE_PARENT_STATUS,
        JSON.stringify({
          type: "parent.status",
          trayKey: "anonymous:1",
          trayLabel: "tray 1",
          overlay: "none",
          paneMode: "none",
          agentQueue: {
            openDiscussionId: "disc-1",
            pendingArchiveDiscussionId: "disc-2",
            pendingArchiveDiscussionGeneration: 11,
            pendingArchiveDiscussionTopic: "Second topic",
            sessions: [],
          },
        }),
      );
      assert.ok(
        env.document.getElementById("agent-archive-confirm-text").textContent.includes("changed"),
        "clear-and-rearm must mark replacement target as changed on desktop",
      );
      env.document.getElementById("discussion-panel").focus();
      ws.sent.length = 0;
      env.document.getElementById("discussion-panel").dispatchEvent(
        new FakeEvent("keydown", { key: "y", code: "KeyY" }),
      );
      assert.equal(
        env.decodedFrames(ws).filter((f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "confirmArchive").length,
        0,
        "first Y after clear-and-rearm must disarm instead of confirming disc-2",
      );
      env.document.getElementById("discussion-panel").dispatchEvent(
        new FakeEvent("keydown", { key: "y", code: "KeyY" }),
      );
      const disc2Confirm = env.decodedFrames(ws).filter(
        (f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "confirmArchive",
      );
      assert.equal(disc2Confirm.length, 1);
      assertJsonEqual(disc2Confirm[0].json, {
        action: "confirmArchive",
        discussionId: "disc-2",
        confirmationGeneration: 11,
        confirmed: true,
      });

      // Agent archive clear-and-rearm + sessionId + confirmationGeneration binding on desktop!
      ws.simulateFrame(
        BRIDGE_PARENT_STATUS,
        JSON.stringify({
          type: "parent.status",
          trayKey: "anonymous:1",
          trayLabel: "tray 1",
          overlay: "none",
          paneMode: "none",
          agentQueue: {
            openDiscussionId: "disc-1",
            pendingArchiveSessionId: "agent-7",
            pendingArchiveSessionGeneration: 3,
            sessions: [],
          },
        }),
      );
      ws.simulateFrame(
        BRIDGE_PARENT_STATUS,
        JSON.stringify({
          type: "parent.status",
          trayKey: "anonymous:1",
          trayLabel: "tray 1",
          overlay: "none",
          paneMode: "none",
          agentQueue: {
            openDiscussionId: "disc-1",
            sessions: [],
          },
        }),
      );
      ws.simulateFrame(
        BRIDGE_PARENT_STATUS,
        JSON.stringify({
          type: "parent.status",
          trayKey: "anonymous:1",
          trayLabel: "tray 1",
          overlay: "none",
          paneMode: "none",
          agentQueue: {
            openDiscussionId: "disc-1",
            pendingArchiveSessionId: "agent-8",
            pendingArchiveSessionGeneration: 4,
            sessions: [],
          },
        }),
      );
      ws.sent.length = 0;
      env.document.getElementById("discussion-panel").dispatchEvent(
        new FakeEvent("keydown", { key: "y", code: "KeyY" }),
      );
      assert.equal(
        env.decodedFrames(ws).filter((f) => f.kind === BROWSER_AGENT_ACTION && f.json?.action === "confirmArchive").length,
        0,
        "first Y after agent clear-and-rearm must disarm",
      );
      env.document.getElementById("discussion-panel").dispatchEvent(
        new FakeEvent("keydown", { key: "y", code: "KeyY" }),
      );
      const agentConfirm = env.decodedFrames(ws).filter(
        (f) => f.kind === BROWSER_AGENT_ACTION && f.json?.action === "confirmArchive",
      );
      assert.equal(agentConfirm.length, 1);
      assertJsonEqual(agentConfirm[0].json, {
        action: "confirmArchive",
        sessionId: "agent-8",
        confirmationGeneration: 4,
        confirmed: true,
      });
    } finally {
      env.cleanup();
    }
  }

  // --- Part B: Mobile R3-H1, R3-H2, R3-H3, R3-H7, R3-H8, R3-M2, R3-M5, S8 ---
  {
    const env = createBrowserEnv(MOBILE_HTML);
    try {
      vm.runInContext(MOBILE_JS, env.ctx);
      let ws = env.sockets[0];
      ws.simulateOpen();

      const composeForm = env.document.getElementById("mobile-compose-form");
      const composeInput = env.document.getElementById("mobile-compose-input");

      // R3-H1: Automatic destination changes on mobile MUST preserve draft ownership!
      // Start with agent-1 (pane 1) and agent-2 (pane 2); auto-selects agent-1.
      ws.simulateFrame(
        BRIDGE_PARENT_STATUS,
        JSON.stringify({
          type: "parent.status",
          trayKey: "anonymous:1",
          trayLabel: "tray 1",
          paneView: { focusedPane: "1" },
          panes: [
            { trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "1", busy: false, focused: true, activeTray: true, agentSessionId: "agent-1" },
            { trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "2", busy: false, focused: false, activeTray: true, agentSessionId: "agent-2" },
          ],
          agentQueue: {
            openDiscussionId: "",
            sessions: [
              { kind: "agent", id: "agent-1", provider: "codex", providerLabel: "Codex", trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "1", state: "idle", stateLabel: "Idle" },
              { kind: "agent", id: "agent-2", provider: "antigravity", providerLabel: "Agy", trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "2", state: "idle", stateLabel: "Idle" },
            ],
          },
        }),
      );
      composeInput.value = "Secret prompt for agent-1";
      composeInput.dispatchEvent(new FakeEvent("input"));

      // (a) agent-1 and pane 1 disappear -> R6-H1: mobile MUST invalidate destination (never auto-switch to writable agent-2) and clear draft!
      ws.simulateFrame(
        BRIDGE_PARENT_STATUS,
        JSON.stringify({
          type: "parent.status",
          trayKey: "anonymous:1",
          trayLabel: "tray 1",
          paneView: { focusedPane: "2" },
          panes: [
            { trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "2", busy: false, focused: true, activeTray: true, agentSessionId: "agent-2" },
          ],
          agentQueue: {
            openDiscussionId: "",
            sessions: [
              { kind: "agent", id: "agent-2", provider: "antigravity", providerLabel: "Agy", trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "2", state: "idle", stateLabel: "Idle" },
            ],
          },
        }),
      );
      assert.ok(env.document.getElementById("mobile-active-title").textContent.includes("Session ended"));
      assert.equal(composeInput.value, "", "agent-1 draft must NEVER leak when agent-1 disappears");

      // Explicitly select agent-2 via Agents sheet for (b).
      env.document.getElementById("mobile-queue-btn").click();
      const qList3 = env.document.getElementById("mobile-queue-list");
      const agyCard3 = qList3.children.find((el) => el.textContent.includes("Agy"));
      assert.ok(agyCard3, "expected Agy card in queue sheet");
      agyCard3.click();
      assert.ok(env.document.getElementById("mobile-active-title").textContent.includes("Agy"));

      // (b) agent-2 disappears while its underlying shell pane 2 stays alive -> invalidates destination & clears draft!
      composeInput.value = "Prompt for agent-2";
      composeInput.dispatchEvent(new FakeEvent("input"));
      ws.simulateFrame(
        BRIDGE_PARENT_STATUS,
        JSON.stringify({
          type: "parent.status",
          trayKey: "anonymous:1",
          trayLabel: "tray 1",
          paneView: { focusedPane: "2" },
          panes: [
            { trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "2", busy: false, focused: true, activeTray: true },
          ],
          agentQueue: {
            openDiscussionId: "",
            sessions: [],
          },
        }),
      );
      assert.ok(env.document.getElementById("mobile-active-title").textContent.includes("Zsh"));
      assert.equal(composeInput.value, "", "agent-2 draft must NEVER leak into underlying shell pane");

      // Explicitly select shell pane 2 via Panes tab for (c).
      env.document.getElementById("mobile-queue-btn").click();
      const panesTabBtn3 = env.document.getElementById("mobile-queue-tabs").querySelectorAll("button").find((b) => b.dataset.tab === "panes");
      assert.ok(panesTabBtn3, "expected Panes tab");
      panesTabBtn3.click();
      const pane2Card3 = qList3.children.find((el) => el.textContent.includes("pane 2"));
      assert.ok(pane2Card3, "expected pane 2 card in Panes tab");
      pane2Card3.click();

      // (c) Shell draft on pane 2 must NOT leak when agent-3 attaches to pane 2!
      composeInput.value = "echo shell-only";
      composeInput.dispatchEvent(new FakeEvent("input"));
      ws.simulateFrame(
        BRIDGE_PARENT_STATUS,
        JSON.stringify({
          type: "parent.status",
          trayKey: "anonymous:1",
          trayLabel: "tray 1",
          paneView: { focusedPane: "2" },
          panes: [
            { trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "2", busy: false, focused: true, activeTray: true, agentSessionId: "agent-3" },
          ],
          agentQueue: {
            openDiscussionId: "",
            sessions: [
              { kind: "agent", id: "agent-3", provider: "codex", providerLabel: "Codex", trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "2", state: "idle", stateLabel: "Idle" },
              { kind: "discussion", id: "disc-1", topic: "Storage engine", state: "unread", stateLabel: "Unread", summaryRevision: 6, turnCount: 4 },
            ],
          },
        }),
      );
      assert.equal(composeInput.value, "", "shell draft must NEVER leak into newly attached agent-3");

      // (d) Discussion draft must NOT leak when disc-1 is archived and mobile auto-switches to agent-3!
      selectMobileQueueItem(env, "Storage engine");
      composeInput.value = "Nudge draft for disc-1";
      composeInput.dispatchEvent(new FakeEvent("input"));
      ws.simulateFrame(
        BRIDGE_PARENT_STATUS,
        JSON.stringify({
          type: "parent.status",
          trayKey: "anonymous:1",
          trayLabel: "tray 1",
          paneView: { focusedPane: "2" },
          panes: [
            { trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "2", busy: false, focused: true, activeTray: true, agentSessionId: "agent-3" },
          ],
          agentQueue: {
            openDiscussionId: "",
            sessions: [
              { kind: "agent", id: "agent-3", provider: "codex", providerLabel: "Codex", trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "2", state: "idle", stateLabel: "Idle" },
            ],
          },
        }),
      );
      assert.equal(env.document.getElementById("mobile-discussion-view").hidden, true);
      assert.equal(composeInput.value, "", "archived discussion draft must NEVER leak to auto-selected agent-3");

      // Re-open disc-1 -> preserved draft restores, and sessionsTruncated=true does NOT evict disc-1!
      ws.simulateFrame(
        BRIDGE_PARENT_STATUS,
        JSON.stringify({
          type: "parent.status",
          trayKey: "anonymous:1",
          trayLabel: "tray 1",
          panes: [
            { trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "2", busy: false, focused: true, activeTray: true, agentSessionId: "agent-3" },
          ],
          agentQueue: {
            openDiscussionId: "disc-1",
            sessions: [
              { kind: "agent", id: "agent-3", provider: "codex", providerLabel: "Codex", trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "2", state: "idle", stateLabel: "Idle" },
              { kind: "discussion", id: "disc-1", topic: "Storage engine", state: "unread", stateLabel: "Unread", summaryRevision: 6, turnCount: 4 },
            ],
          },
        }),
      );
      // R9-H1: Broadcast openDiscussion preserves invalidation barrier & keeps composer empty;
      // explicit local selection via Queue restores the saved draft!
      ws.simulateFrame(BRIDGE_UI_EVENT, JSON.stringify({ event: "openDiscussion", discussionId: "disc-1" }));
      assert.equal(composeInput.value, "", "broadcast openDiscussion after disappearance must keep composer empty");
      selectMobileQueueItem(env, "Storage engine");
      assert.equal(composeInput.value, "Nudge draft for disc-1");
      ws.simulateFrame(
        BRIDGE_PARENT_STATUS,
        JSON.stringify({
          type: "parent.status",
          trayKey: "anonymous:1",
          trayLabel: "tray 1",
          panes: [],
          agentQueue: {
            openDiscussionId: "disc-1",
            sessionsTruncated: true,
            sessions: [],
          },
        }),
      );
      assert.equal(
        env.document.getElementById("mobile-discussion-view").hidden,
        false,
        "sessionsTruncated=true must not evict selected discussion on mobile",
      );

      // Section 8 reconnect reconciliation: if desktop switched openDiscussionId to disc-2 while
      // mobile was disconnected, first parent.status after reconnect reconciles to disc-2 cleanly
      // while preserving disc-1's draft!
      const prevSockCountForSync = env.sockets.length;
      ws.simulateClose();
      for (let i = 0; i < 20 && env.sockets.length === prevSockCountForSync; ++i) {
        await new Promise((resolve) => setTimeout(resolve, 15));
      }
      assert.ok(env.sockets.length > prevSockCountForSync);
      ws = env.sockets[env.sockets.length - 1];
      ws.simulateOpen();
      ws.simulateFrame(
        BRIDGE_PARENT_STATUS,
        JSON.stringify({
          type: "parent.status",
          trayKey: "anonymous:1",
          trayLabel: "tray 1",
          panes: [],
          agentQueue: {
            openDiscussionId: "disc-2",
            sessions: [
              { kind: "discussion", id: "disc-1", topic: "Storage engine", state: "unread", stateLabel: "Unread", summaryRevision: 6, turnCount: 4 },
              { kind: "discussion", id: "disc-2", topic: "Auth overhaul", state: "unread", stateLabel: "Unread", summaryRevision: 2, turnCount: 1 },
            ],
          },
        }),
      );
      assert.ok(
        env.document.getElementById("mobile-active-title").textContent.includes("Auth overhaul"),
        "mobile reconnect must reconcile to authoritative openDiscussionId when switched offline",
      );
      assert.equal(composeInput.value, "", "disc-1 draft must stay isolated when reconciling to disc-2");
      // Return to disc-1 for remaining R3 assertions.
      // R9-H1: Broadcast openDiscussion preserves invalidation barrier & keeps composer empty;
      // explicit local selection via Queue restores the saved draft!
      ws.simulateFrame(BRIDGE_UI_EVENT, JSON.stringify({ event: "openDiscussion", discussionId: "disc-1" }));
      assert.equal(composeInput.value, "", "broadcast openDiscussion after disappearance must keep composer empty");
      selectMobileQueueItem(env, "Storage engine");
      assert.equal(composeInput.value, "Nudge draft for disc-1");

      // R3-M2 & R3-M5 on mobile: summaryTruncated banner + historical approvedHandoffPrompt ignored on newer rev!
      ws.simulateFrame(
        BRIDGE_UI_EVENT,
        JSON.stringify({
          event: "discussionDetail",
          discussion: makeDetail({
            id: "disc-1",
            summaryRevision: 6,
            handoffSummaryRevision: 4,
            approvedHandoffPrompt: "STALE MOBILE REV 4 PROMPT",
            handoffPromptPreview: "FRESH MOBILE REV 6 PREVIEW\n",
            summaryTruncated: true,
          }),
        }),
      );
      assert.ok(
        env.document.getElementById("mobile-discussion-banner").textContent.includes(
          "Summary compacted for transport; open transcript for full detail",
        ),
        "mobile banner must display summary compaction warning",
      );

      // R3-H7 on mobile: rejected nudge preserves draft & decision chips!
      const discBody = env.document.getElementById("mobile-discussion-body");
      const chipsEl = env.document.getElementById("mobile-discussion-chips");
      findButtonByText(discBody, "JSONL").click();
      composeInput.value = "Critical mobile nudge";
      composeInput.dispatchEvent(new FakeEvent("input"));
      ws.sent.length = 0;
      composeForm.dispatchEvent(new FakeEvent("submit", { bubbles: true, cancelable: true }));
      const mnFrame = env.decodedFrames(ws).find(
        (f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "nudge",
      );
      assert.ok(mnFrame && mnFrame.json.requestId);
      ws.simulateFrame(
        BRIDGE_UI_EVENT,
        JSON.stringify({
          event: "discussionNudgeResult",
          requestId: mnFrame.json.requestId,
          discussionId: "disc-1",
          ok: false,
          error: "Mobile nudge disk failure",
        }),
      );
      assert.equal(composeInput.value, "Critical mobile nudge");
      assert.equal(chipsEl.hidden, false);
      assert.ok(env.document.getElementById("mobile-notice-bar").textContent.includes("Mobile nudge disk failure"));

      // R3-H2 + R3-M5 on mobile: competing binding before discussionHandoffResult(ok=false) keeps sheet open!
      const discBar = env.document.getElementById("mobile-discussion-bar");
      findButtonByText(discBar, "Hand off").click();
      const handoffSheet = env.document.getElementById("mobile-handoff-sheet");
      const handoffPrompt = env.document.getElementById("mobile-handoff-prompt");
      const handoffSubmit = env.document.getElementById("mobile-handoff-submit-btn");
      assert.equal(handoffSheet.hidden, false);
      assert.equal(handoffPrompt.value, "FRESH MOBILE REV 6 PREVIEW\n");

      handoffPrompt.value = "My mobile edited prompt\n";
      ws.sent.length = 0;
      handoffSubmit.click();
      const mhFail = env.decodedFrames(ws).find(
        (f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "handoff",
      );
      assert.ok(mhFail && mhFail.json.requestId);

      ws.simulateFrame(
        BRIDGE_UI_EVENT,
        JSON.stringify({
          event: "discussionDetail",
          discussion: makeDetail({ id: "disc-1", summaryRevision: 6, boundImplementerSessionId: "agent-rival" }),
        }),
      );
      ws.simulateFrame(
        BRIDGE_PARENT_STATUS,
        JSON.stringify({
          type: "parent.status",
          trayKey: "anonymous:1",
          trayLabel: "tray 1",
          panes: [
            { trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "9", busy: false, focused: true, activeTray: true, agentSessionId: "agent-rival" },
          ],
          agentQueue: {
            openDiscussionId: "disc-1",
            sessions: [
              { kind: "agent", id: "agent-rival", provider: "codex", providerLabel: "Codex", trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "9", state: "working", stateLabel: "Working" },
              { kind: "discussion", id: "disc-1", topic: "Storage engine", state: "idle", stateLabel: "Idle", summaryRevision: 6, boundImplementerSessionId: "agent-rival" },
            ],
          },
        }),
      );
      assert.equal(handoffSheet.hidden, false, "competing binding must not hide mobile handoff sheet");
      assert.equal(handoffPrompt.value, "My mobile edited prompt\n");

      ws.simulateFrame(
        BRIDGE_UI_EVENT,
        JSON.stringify({
          event: "discussionHandoffResult",
          requestId: mhFail.json.requestId,
          discussionId: "disc-1",
          ok: false,
          error: "Rival handoff won",
        }),
      );
      assert.equal(handoffSheet.hidden, false);
      assert.equal(handoffSubmit.disabled, false);
      assert.equal(handoffPrompt.value, "My mobile edited prompt\n");
      assert.ok(env.document.getElementById("mobile-notice-bar").textContent.includes("Rival handoff won"));

      // R3-H3: Confirmed mobile handoff session survives reconnect BEFORE parent.status carries it!
      ws.sent.length = 0;
      handoffSubmit.click();
      const mhRecon = env.decodedFrames(ws).find(
        (f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "handoff",
      );
      assert.ok(mhRecon && mhRecon.json.requestId);
      ws.simulateFrame(
        BRIDGE_UI_EVENT,
        JSON.stringify({
          event: "discussionHandoffResult",
          requestId: mhRecon.json.requestId,
          discussionId: "disc-1",
          ok: true,
          sessionId: "agent-recon",
        }),
      );
      assert.equal(handoffSheet.hidden, true);
      assert.equal(env.document.getElementById("mobile-discussion-view").hidden, false);

      // Disconnect and reconnect BEFORE parent.status includes agent-recon!
      const prevCount = env.sockets.length;
      ws.simulateClose();
      for (let i = 0; i < 20 && env.sockets.length === prevCount; ++i) {
        await new Promise((resolve) => setTimeout(resolve, 15));
      }
      assert.ok(env.sockets.length > prevCount);
      ws = env.sockets[env.sockets.length - 1];
      ws.simulateOpen();

      // Now parent.status arrives on the reconnected socket with agent-recon -> mobile MUST transition!
      ws.simulateFrame(
        BRIDGE_PARENT_STATUS,
        JSON.stringify({
          type: "parent.status",
          trayKey: "anonymous:1",
          trayLabel: "tray 1",
          panes: [
            { trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "10", busy: false, focused: true, activeTray: true, agentSessionId: "agent-recon" },
          ],
          agentQueue: {
            openDiscussionId: "",
            sessions: [
              { kind: "agent", id: "agent-recon", provider: "codex", providerLabel: "Codex", trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "10", state: "working", stateLabel: "Working" },
              { kind: "discussion", id: "disc-1", topic: "Storage engine", state: "idle", stateLabel: "Idle", summaryRevision: 6, boundImplementerSessionId: "agent-recon" },
            ],
          },
        }),
      );
      assert.equal(env.document.getElementById("mobile-discussion-view").hidden, true, "confirmed handoff must survive reconnect and select agent-recon");
      assert.ok(env.document.getElementById("mobile-active-title").textContent.includes("Codex"));

      // R3-H8 on mobile: clear-and-rearm guard + agent sessionId & confirmationGeneration binding!
      env.document.getElementById("mobile-queue-btn").click();
      env.document.getElementById("mobile-queue-tabs").querySelectorAll("button").find((b) => b.dataset.tab === "agents").click();
      ws.simulateFrame(
        BRIDGE_PARENT_STATUS,
        JSON.stringify({
          type: "parent.status",
          trayKey: "anonymous:1",
          trayLabel: "tray 1",
          panes: [],
          agentQueue: {
            pendingArchiveDiscussionId: "disc-1",
            pendingArchiveDiscussionGeneration: 10,
            pendingArchiveDiscussionTopic: "First",
            sessions: [],
          },
        }),
      );
      ws.simulateFrame(
        BRIDGE_PARENT_STATUS,
        JSON.stringify({
          type: "parent.status",
          trayKey: "anonymous:1",
          trayLabel: "tray 1",
          panes: [],
          agentQueue: { sessions: [] },
        }),
      );
      ws.simulateFrame(
        BRIDGE_PARENT_STATUS,
        JSON.stringify({
          type: "parent.status",
          trayKey: "anonymous:1",
          trayLabel: "tray 1",
          panes: [],
          agentQueue: {
            pendingArchiveSessionId: "agent-8",
            pendingArchiveSessionGeneration: 4,
            sessions: [],
          },
        }),
      );
      assert.ok(env.document.getElementById("mobile-archive-confirm-text").textContent.includes("changed"));
      ws.sent.length = 0;
      env.document.getElementById("mobile-archive-yes").click();
      assert.equal(
        env.decodedFrames(ws).filter((f) => f.kind === BROWSER_AGENT_ACTION && f.json?.action === "confirmArchive").length,
        0,
        "first mobile tap after clear-and-rearm must disarm",
      );
      env.document.getElementById("mobile-archive-yes").click();
      const mAgentConfirm = env.decodedFrames(ws).filter(
        (f) => f.kind === BROWSER_AGENT_ACTION && f.json?.action === "confirmArchive",
      );
      assert.equal(mAgentConfirm.length, 1);
      assertJsonEqual(mAgentConfirm[0].json, {
        action: "confirmArchive",
        sessionId: "agent-8",
        confirmationGeneration: 4,
        confirmed: true,
      });
    } finally {
      env.cleanup();
    }
  }
}

// ---------------------------------------------------------------------------
// 7. Round 4 Hardening (R4-H1, R4-H5, R4-H6, Section 6 reconnect truncation)
// ---------------------------------------------------------------------------
async function testDesktopAndMobileRound4Hardening() {
  const BROWSER_AGENT_ACTION = "B";
  const sharedPrefix = "P".repeat(160);
  const fullOptA = `${sharedPrefix} -- OPTION_ALPHA`;
  const fullOptB = `${sharedPrefix} -- OPTION_BETA`;
  const elidedOptA = `${"P".repeat(50)} ... OPTION_ALPHA`;
  const elidedOptB = `${"P".repeat(50)} ... OPTION_BETA`;

  // --- Part A: Desktop R4-H5 (per-discussion decisions & notices across switches) + R4-H6 ---
  {
    const env = createBrowserEnv(BROWSER_HTML);
    try {
      vm.runInContext(
        `${BROWSER_DISCUSSION_JS}\nwindow.__createDiscussionController = createDiscussionController;`,
        env.ctx,
      );
      const sentDiscussion = [];
      const controller = env.window.__createDiscussionController({
        getActiveOverlay: () => "none",
        getAgentQueue: () => ({}),
        sendDiscussionAction: (payload) => {
          sentDiscussion.push(payload);
          return true;
        },
        sendAgentAction: () => {},
        revealLedgerItem: () => {},
        armPendingDesktopClaim: () => {},
        focusActiveTerminal: () => {},
        onPanelStateChange: () => {},
      });

      const bodyEl = env.document.getElementById("discussion-body");
      const nudgeInput = env.document.getElementById("discussion-nudge-input");
      const nudgeSendBtn = env.document.getElementById("discussion-nudge-send");
      const noticeEl = env.document.getElementById("discussion-composer-notice");
      const chipsEl = env.document.getElementById("discussion-composer-chips");

      // Open disc-1 with compacted options & truncated decisions list (R4-H6 + R8-H3).
      controller.openDiscussion("disc-1");
      env.window.dispatchEvent(
        new FakeCustomEvent("moe-ui-event", {
          detail: {
            event: "discussionDetail",
            discussion: makeDetail({
              id: "disc-1",
              summaryRevision: 4,
              decisionsTruncated: true,
              totalBatchedUserDecisions: 2,
              batchedUserDecisions: [
                {
                  id: "u1",
                  question: "Pick storage strategy?",
                  options: [elidedOptA, elidedOptB],
                  optionsElided: true,
                  optionsTruncated: true,
                  textTruncated: true,
                  recommendation: elidedOptA,
                },
              ],
            }),
          },
        }),
      );

      // R8-H3: Elided preview options MUST be disabled until "Load full decisions" loads full text!
      const elidedBtnB = findButtonByText(bodyEl, elidedOptB);
      assert.ok(elidedBtnB, "compacted preview should still render elided option label");
      assert.equal(elidedBtnB.disabled, true, "R8-H3 desktop: elided preview option must be disabled");
      elidedBtnB.click();
      assert.equal(chipsEl.hidden, true, "R8-H3 desktop: clicking disabled elided option must not select it");

      // R4-H6: Click "Load full decisions" -> correlated loadDecisions -> full options replace elided text!
      sentDiscussion.length = 0;
      const loadFullBtn = findButtonByText(bodyEl, "Load full decisions");
      assert.ok(loadFullBtn, "compacted decisions must expose Load full decisions button on desktop");
      loadFullBtn.click();
      const loadDecReq = sentDiscussion.find((a) => a.action === "loadDecisions");
      assert.ok(loadDecReq && loadDecReq.requestId);
      assert.equal(loadDecReq.discussionId, "disc-1");
      assert.equal(loadDecReq.fromIndex, 0);

      // Wrong requestId ignored.
      env.window.dispatchEvent(
        new FakeCustomEvent("moe-ui-event", {
          detail: {
            event: "discussionDecisionsPage",
            discussionId: "disc-1",
            requestId: "wrong-dec-req",
            fromIndex: 0,
            totalDecisions: 2,
            nextIndex: 2,
            hasMore: false,
            decisions: [{ id: "u1", question: "BAD", options: ["BAD"], optionsTruncated: false }],
          },
        }),
      );
      assert.ok(!bodyEl.textContent.includes("BAD"));

      // Correlated page delivers full untruncated options & decision u2.
      env.window.dispatchEvent(
        new FakeCustomEvent("moe-ui-event", {
          detail: {
            event: "discussionDecisionsPage",
            discussionId: "disc-1",
            requestId: loadDecReq.requestId,
            summaryRevision: loadDecReq.summaryRevision,
            fromIndex: 0,
            totalDecisions: 2,
            nextIndex: 2,
            hasMore: false,
            decisions: [
              {
                id: "u1",
                question: "Pick storage strategy?",
                options: [fullOptA, fullOptB],
                optionsTruncated: false,
                recommendation: fullOptA,
              },
              {
                id: "u2",
                question: "Retention window?",
                options: ["7 days", "30 days"],
                optionsTruncated: false,
              },
            ],
          },
        }),
      );
      assert.ok(bodyEl.textContent.includes(fullOptB), "full untruncated option text must render after loadDecisions");
      assert.ok(bodyEl.textContent.includes("Retention window?"), "omitted decision u2 must appear after loadDecisions");

      // Select 2nd full option (index 1) + type draft -> submit nudge -> immediately switch to disc-2!
      const fullBtnB = findButtonByText(bodyEl, fullOptB);
      assert.ok(fullBtnB && !fullBtnB.disabled, "full option button must be enabled after loadDecisions");
      fullBtnB.click();
      assert.ok(chipsEl.textContent.includes(fullOptB), "selected option chip label must show full text");
      nudgeInput.value = "Retryable desktop nudge";
      nudgeInput.dispatchEvent(new FakeEvent("input"));
      sentDiscussion.length = 0;
      nudgeSendBtn.click();
      const dNudge1 = sentDiscussion.find((a) => a.action === "nudge");
      assert.ok(dNudge1 && dNudge1.requestId);
      assertJsonEqual(dNudge1, {
        action: "nudge",
        discussionId: "disc-1",
        message: "Retryable desktop nudge",
        answeredDecisionIds: ["u1"],
        selectedOptions: [{ decisionId: "u1", optionIndex: 1 }],
        requestId: dNudge1.requestId,
      });

      // Switch to disc-2 BEFORE server replies -> disc-2 composer is clean (no leaked draft/chips/notice).
      controller.openDiscussion("disc-2");
      assert.equal(nudgeInput.value, "");
      assert.equal(chipsEl.hidden, true);
      assert.equal(noticeEl.hidden, true);

      // Server rejects disc-1's nudge while user is viewing disc-2!
      env.window.dispatchEvent(
        new FakeCustomEvent("moe-ui-event", {
          detail: {
            event: "discussionNudgeResult",
            requestId: dNudge1.requestId,
            discussionId: "disc-1",
            ok: false,
            error: "Desktop persist failed for disc-1",
          },
        }),
      );
      // Notice must NOT appear on disc-2!
      assert.equal(noticeEl.hidden, true, "disc-1 error must not bleed onto disc-2");

      // Switch back to disc-1 -> draft, u1 decision chip, AND error notice MUST ALL restore!
      controller.openDiscussion("disc-1");
      assert.equal(nudgeInput.value, "Retryable desktop nudge", "disc-1 draft must restore");
      assert.equal(chipsEl.hidden, false, "disc-1 decision chip must survive switch and rejection");
      assert.ok(chipsEl.textContent.includes("u1"));
      assert.equal(noticeEl.hidden, false, "disc-1 rejection notice must restore on return");
      assert.ok(noticeEl.textContent.includes("Desktop persist failed for disc-1"));

      // Deliver compacted detail again (with decisionsTruncated: true) -> u1 stays selected.
      env.window.dispatchEvent(
        new FakeCustomEvent("moe-ui-event", {
          detail: {
            event: "discussionDetail",
            discussion: makeDetail({
              id: "disc-1",
              summaryRevision: 4,
              decisionsTruncated: true,
              totalBatchedUserDecisions: 2,
              batchedUserDecisions: [
                {
                  id: "u1",
                  question: "Pick storage strategy?",
                  options: [elidedOptA, elidedOptB],
                  optionsElided: true,
                  optionsTruncated: true,
                  textTruncated: true,
                  recommendation: elidedOptA,
                },
              ],
            }),
          },
        }),
      );
      assert.equal(chipsEl.hidden, false);

      // Decision-only nudge on disc-1 -> switch to disc-2 -> ok=true clears u1 selection on disc-1!
      nudgeInput.value = "";
      nudgeInput.dispatchEvent(new FakeEvent("input"));
      sentDiscussion.length = 0;
      nudgeSendBtn.click();
      const dNudge2 = sentDiscussion.find((a) => a.action === "nudge");
      assert.ok(dNudge2);
      assert.equal(dNudge2.message, "");
      assertJsonEqual(dNudge2.selectedOptions, [{ decisionId: "u1", optionIndex: 1 }]);
      controller.openDiscussion("disc-2");
      env.window.dispatchEvent(
        new FakeCustomEvent("moe-ui-event", {
          detail: {
            event: "discussionNudgeResult",
            requestId: dNudge2.requestId,
            discussionId: "disc-1",
            ok: true,
          },
        }),
      );
      controller.openDiscussion("disc-1");
      assert.equal(chipsEl.hidden, true, "confirmed decision-only nudge must clear chip even when settled off-screen");
    } finally {
      env.cleanup();
    }
  }

  // --- Part B: Mobile R4-H1 (truncated status agent attach), R4-H5, R4-H6, Section 6 ---
  {
    const env = createBrowserEnv(MOBILE_HTML);
    try {
      vm.runInContext(MOBILE_JS, env.ctx);
      let ws = env.sockets[0];
      ws.simulateOpen();

      const composeForm = env.document.getElementById("mobile-compose-form");
      const composeInput = env.document.getElementById("mobile-compose-input");
      const activeTitle = env.document.getElementById("mobile-active-title");
      const noticeBar = env.document.getElementById("mobile-notice-bar");

      // Start on shell pane 2 with shell draft "echo shell-only".
      ws.simulateFrame(
        BRIDGE_PARENT_STATUS,
        JSON.stringify({
          type: "parent.status",
          trayKey: "anonymous:1",
          trayLabel: "tray 1",
          paneView: { focusedPane: "2" },
          panes: [
            { trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "2", busy: false, focused: true, activeTray: true },
          ],
          agentQueue: { openDiscussionId: "", sessions: [] },
        }),
      );
      assert.ok(activeTitle.textContent.includes("Zsh"));
      composeInput.value = "echo shell-only";
      composeInput.dispatchEvent(new FakeEvent("input"));

      // R4-H1: agent-3 attaches to pane 2 while status is truncated (sessionsTruncated: true, sessions: [])!
      ws.simulateFrame(
        BRIDGE_PARENT_STATUS,
        JSON.stringify({
          type: "parent.status",
          trayKey: "anonymous:1",
          trayLabel: "tray 1",
          paneView: { focusedPane: "2" },
          panes: [
            { trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "2", busy: true, focused: true, activeTray: true, agentSessionId: "agent-3" },
          ],
          agentQueue: {
            openDiscussionId: "",
            sessionsTruncated: true,
            sessions: [],
          },
        }),
      );
      assert.equal(composeInput.value, "", "R4-H1 + R7-H1: shell draft must NOT leak when agent attaches under truncated status");
      assert.ok(
        !activeTitle.textContent.includes("Zsh") && activeTitle.textContent.includes("Pane ownership changed"),
        `R7-H1: involuntary shell->agent attachment must invalidate destination (got: ${activeTitle.textContent})`,
      );
      assert.equal(composeForm.hidden, false, "R4-H1: syncing agent pane must not fall into raw shell mode");

      // Explicitly select pane 2 in Panes tab -> now shows Agent syncing (still blocks raw input while syncing)!
      env.document.getElementById("mobile-queue-btn").click();
      env.document.getElementById("mobile-queue-tabs").querySelectorAll("button").find((b) => b.dataset.tab === "panes").click();
      env.document.getElementById("mobile-queue-list").children.find((el) => el.textContent.includes("pane 2")).click();
      assert.ok(
        !activeTitle.textContent.includes("Zsh") && activeTitle.textContent.includes("Agent syncing"),
        `R4-H1: header must show Agent syncing instead of Zsh (got: ${activeTitle.textContent})`,
      );

      // Typing & submitting while agent-3 is still syncing MUST block raw pane input and preserve draft!
      composeInput.value = "Prompt waiting for agent-3";
      composeInput.dispatchEvent(new FakeEvent("input"));
      ws.sent.length = 0;
      composeForm.dispatchEvent(new FakeEvent("submit", { bubbles: true, cancelable: true }));
      assert.equal(
        env.decodedFrames(ws).filter((f) => f.kind === BROWSER_PANE_INPUT || f.kind === BROWSER_AGENT_ACTION).length,
        0,
        "R4-H1: syncing agent pane must NOT emit raw pane input or agent actions",
      );
      assert.equal(composeInput.value, "Prompt waiting for agent-3", "R4-H1: syncing draft must be preserved");
      assert.ok(noticeBar.textContent.includes("syncing"));

      // Once untruncated status arrives with agent-3 row, preserved draft submits cleanly via injectPrompt!
      ws.simulateFrame(
        BRIDGE_PARENT_STATUS,
        JSON.stringify({
          type: "parent.status",
          trayKey: "anonymous:1",
          trayLabel: "tray 1",
          paneView: { focusedPane: "2" },
          panes: [
            { trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "2", busy: true, focused: true, activeTray: true, agentSessionId: "agent-3" },
          ],
          agentQueue: {
            openDiscussionId: "",
            sessionsTruncated: false,
            sessions: [
              { kind: "agent", id: "agent-3", provider: "codex", providerLabel: "Codex", trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "2", state: "idle", stateLabel: "Idle" },
              { kind: "discussion", id: "disc-1", topic: "Storage engine", state: "unread", stateLabel: "Unread", summaryRevision: 4, turnCount: 2 },
              { kind: "discussion", id: "disc-2", topic: "Auth overhaul", state: "unread", stateLabel: "Unread", summaryRevision: 2, turnCount: 1 },
            ],
          },
        }),
      );
      assert.ok(activeTitle.textContent.includes("Codex"));
      assert.equal(composeInput.value, "Prompt waiting for agent-3");
      ws.sent.length = 0;
      composeForm.dispatchEvent(new FakeEvent("submit", { bubbles: true, cancelable: true }));
      const injectFrames = env.decodedFrames(ws).filter(
        (f) => f.kind === BROWSER_AGENT_ACTION && f.json?.action === "injectPrompt",
      );
      assert.equal(injectFrames.length, 1);
      assert.equal(injectFrames[0].json.sessionId, "agent-3");
      assert.equal(injectFrames[0].json.initialPrompt, "Prompt waiting for agent-3");

      // R4-H5 + R4-H6 on Mobile: open disc-1 with compacted options, select index 1, submit, switch to disc-2, reject, return!
      ws.simulateFrame(BRIDGE_UI_EVENT, JSON.stringify({ event: "openDiscussion", discussionId: "disc-1" }));
      ws.simulateFrame(
        BRIDGE_UI_EVENT,
        JSON.stringify({
          event: "discussionDetail",
          discussion: makeDetail({
            id: "disc-1",
            summaryRevision: 4,
            decisionsTruncated: true,
            totalBatchedUserDecisions: 2,
            batchedUserDecisions: [
              {
                id: "u1",
                question: "Pick storage strategy?",
                options: [elidedOptA, elidedOptB],
                optionsTruncated: true,
                textTruncated: true,
                recommendation: elidedOptA,
              },
            ],
          }),
        }),
      );
      const discBody = env.document.getElementById("mobile-discussion-body");
      const discBanner = env.document.getElementById("mobile-discussion-banner");
      const chipsEl = env.document.getElementById("mobile-discussion-chips");

      // R8-H3 on mobile: Elided preview options MUST be disabled until "Load full decisions" loads full text!
      const mElidedBtnB = findButtonByText(discBody, elidedOptB);
      assert.ok(mElidedBtnB && mElidedBtnB.disabled, "R8-H3 mobile: elided preview option must be disabled");
      mElidedBtnB.click();
      assert.equal(chipsEl.hidden, true, "R8-H3 mobile: clicking disabled elided option must not select it");

      // R4-H6 on mobile: Load full decisions replaces elided options with full untruncated text.
      ws.sent.length = 0;
      const mLoadFullBtn = findButtonByText(discBody, "Load full decisions");
      assert.ok(mLoadFullBtn, "mobile compacted decisions must expose Load full decisions button");
      mLoadFullBtn.click();
      const mLoadDecReq = env.decodedFrames(ws).find(
        (f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "loadDecisions",
      );
      assert.ok(mLoadDecReq && mLoadDecReq.json.requestId);
      ws.simulateFrame(
        BRIDGE_UI_EVENT,
        JSON.stringify({
          event: "discussionDecisionsPage",
          discussionId: "disc-1",
          requestId: mLoadDecReq.json.requestId,
          summaryRevision: mLoadDecReq.json.summaryRevision,
          fromIndex: 0,
          totalDecisions: 2,
          nextIndex: 2,
          hasMore: false,
          decisions: [
            {
              id: "u1",
              question: "Pick storage strategy?",
              options: [fullOptA, fullOptB],
              optionsTruncated: false,
              recommendation: fullOptA,
            },
            {
              id: "u2",
              question: "Retention window?",
              options: ["7 days", "30 days"],
              optionsTruncated: false,
            },
          ],
        }),
      );
      assert.ok(discBody.textContent.includes(fullOptB));
      assert.ok(discBody.textContent.includes("Retention window?"));

      const mFullBtnB = findButtonByText(discBody, fullOptB);
      assert.ok(mFullBtnB && !mFullBtnB.disabled, "mobile full option button must be enabled after loadDecisions");
      mFullBtnB.click();
      composeInput.value = "Retryable mobile nudge";
      composeInput.dispatchEvent(new FakeEvent("input"));
      ws.sent.length = 0;
      composeForm.dispatchEvent(new FakeEvent("submit", { bubbles: true, cancelable: true }));
      const mNudge1 = env.decodedFrames(ws).find(
        (f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "nudge",
      );
      assert.ok(mNudge1 && mNudge1.json.requestId);
      assertJsonEqual(mNudge1.json, {
        action: "nudge",
        discussionId: "disc-1",
        message: "Retryable mobile nudge",
        answeredDecisionIds: ["u1"],
        selectedOptions: [{ decisionId: "u1", optionIndex: 1 }],
        requestId: mNudge1.json.requestId,
      });

      // Switch to disc-2 BEFORE server replies -> reject disc-1 -> switch back to disc-1!
      ws.simulateFrame(BRIDGE_UI_EVENT, JSON.stringify({ event: "openDiscussion", discussionId: "disc-2" }));
      assert.equal(composeInput.value, "");
      assert.equal(chipsEl.hidden, true);
      ws.simulateFrame(
        BRIDGE_UI_EVENT,
        JSON.stringify({
          event: "discussionNudgeResult",
          requestId: mNudge1.json.requestId,
          discussionId: "disc-1",
          ok: false,
          error: "Mobile persist failed for disc-1",
        }),
      );
      ws.simulateFrame(BRIDGE_UI_EVENT, JSON.stringify({ event: "openDiscussion", discussionId: "disc-1" }));
      assert.equal(composeInput.value, "", "broadcast openDiscussion must not auto-restore disc-1 draft");
      selectMobileQueueItem(env, "Storage engine");
      assert.equal(composeInput.value, "Retryable mobile nudge", "mobile disc-1 draft must restore on explicit selection");
      assert.equal(chipsEl.hidden, false, "mobile disc-1 decision chip must survive switch and rejection");
      assert.ok(noticeBar.textContent.includes("Mobile persist failed for disc-1"));

      ws.simulateFrame(
        BRIDGE_UI_EVENT,
        JSON.stringify({
          event: "discussionDetail",
          discussion: makeDetail({
            id: "disc-1",
            summaryRevision: 4,
            decisionsTruncated: true,
            totalBatchedUserDecisions: 2,
            batchedUserDecisions: [
              {
                id: "u1",
                question: "Pick storage strategy?",
                options: [elidedOptA, elidedOptB],
                optionsElided: true,
                optionsTruncated: true,
                textTruncated: true,
                recommendation: elidedOptA,
              },
            ],
          }),
        }),
      );
      assert.ok(discBanner.textContent.includes("Mobile persist failed for disc-1"), "mobile banner must show preserved rejection");

      // Section 6: Mobile reconnect across initially truncated status -> reconciles on first full status!
      const prevSockCount = env.sockets.length;
      ws.simulateClose();
      for (let i = 0; i < 20 && env.sockets.length === prevSockCount; ++i) {
        await new Promise((resolve) => setTimeout(resolve, 15));
      }
      assert.ok(env.sockets.length > prevSockCount);
      ws = env.sockets[env.sockets.length - 1];
      ws.simulateOpen();

      // Reconnect status #1 is truncated and omits disc-2 -> must stay on disc-1 AND keep reconnect sync pending!
      ws.simulateFrame(
        BRIDGE_PARENT_STATUS,
        JSON.stringify({
          type: "parent.status",
          trayKey: "anonymous:1",
          trayLabel: "tray 1",
          panes: [],
          agentQueue: {
            openDiscussionId: "disc-2",
            sessionsTruncated: true,
            sessions: [],
          },
        }),
      );
      assert.equal(env.document.getElementById("mobile-discussion-view").hidden, false);
      assert.ok(activeTitle.textContent.includes("Storage engine"));

      // Reconnect status #2 includes disc-2 -> MUST reconcile to disc-2 while preserving disc-1 draft!
      ws.simulateFrame(
        BRIDGE_PARENT_STATUS,
        JSON.stringify({
          type: "parent.status",
          trayKey: "anonymous:1",
          trayLabel: "tray 1",
          panes: [],
          agentQueue: {
            openDiscussionId: "disc-2",
            sessionsTruncated: false,
            sessions: [
              { kind: "discussion", id: "disc-1", topic: "Storage engine", state: "unread", stateLabel: "Unread", summaryRevision: 4, turnCount: 2 },
              { kind: "discussion", id: "disc-2", topic: "Auth overhaul", state: "unread", stateLabel: "Unread", summaryRevision: 2, turnCount: 1 },
            ],
          },
        }),
      );
      assert.ok(
        activeTitle.textContent.includes("Auth overhaul"),
        "Section 6: mobile must reconcile to disc-2 once untruncated post-reconnect status arrives",
      );
      assert.equal(composeInput.value, "", "disc-1 draft must stay isolated when reconciling after truncated reconnect");
    } finally {
      env.cleanup();
    }
  }
}

// ---------------------------------------------------------------------------
// 7. Round 5 hardening: R5-H1 mobile closed/interrupted/replaced agent safety,
// R5-H3 immutable option tokens across reorder (desktop & mobile),
// R5-H4 dedicated multi-page decision cursor (desktop & mobile),
// R5-M5 minimal statusTruncated reconnect preserving structured drafts.
// ---------------------------------------------------------------------------
async function testDesktopAndMobileRound5Hardening() {
  const BROWSER_AGENT_ACTION = "B";

  // --- Part A: Desktop R5-H3 (option reorder) + R5-H4 (multi-page decision cursor) ---
  {
    const env = createBrowserEnv(BROWSER_HTML);
    try {
      vm.runInContext(
        `${BROWSER_DISCUSSION_JS}\nwindow.__createDiscussionController = createDiscussionController;`,
        env.ctx,
      );
      const sentDiscussion = [];
      const controller = env.window.__createDiscussionController({
        getActiveOverlay: () => "none",
        getAgentQueue: () => ({ activeWorkspacePath: "/tmp/proj", activeWorkspaceIsGit: true }),
        sendDiscussionAction: (payload) => {
          sentDiscussion.push(payload);
          return true;
        },
        sendAgentAction: () => true,
        revealLedgerItem: () => {},
        armPendingDesktopClaim: () => {},
        focusActiveTerminal: () => {},
        onPanelStateChange: () => {},
      });

      const bodyEl = env.document.getElementById("discussion-body");
      const chipsEl = env.document.getElementById("discussion-composer-chips");
      const noticeEl = env.document.getElementById("discussion-composer-notice");
      const nudgeInput = env.document.getElementById("discussion-nudge-input");
      const nudgeSendBtn = env.document.getElementById("discussion-nudge-send");

      controller.openDiscussion("disc-1");

      // R5-H3: Select "Keep" (index 0, token "tok-keep"), enter draft text, then reorder options!
      env.window.dispatchEvent(
        new FakeCustomEvent("moe-ui-event", {
          detail: {
            event: "discussionDetail",
            discussion: makeDetail({
              id: "disc-1",
              summaryRevision: 4,
              batchedUserDecisions: [
                {
                  id: "u1",
                  question: "Keep or delete legacy cache?",
                  options: ["Keep", "Delete"],
                  optionTokens: ["tok-keep", "tok-del"],
                  recommendation: "Keep",
                },
              ],
            }),
          },
        }),
      );
      findButtonByText(bodyEl, "Keep").click();
      assert.equal(chipsEl.hidden, false);
      assert.ok(chipsEl.textContent.includes("Keep"));
      nudgeInput.value = "Preserve audit history";
      nudgeInput.dispatchEvent(new FakeEvent("input"));

      // Next revision swaps options to ["Delete", "Keep"] with matching swapped optionTokens!
      env.window.dispatchEvent(
        new FakeCustomEvent("moe-ui-event", {
          detail: {
            event: "discussionDetail",
            discussion: makeDetail({
              id: "disc-1",
              summaryRevision: 5,
              batchedUserDecisions: [
                {
                  id: "u1",
                  question: "Keep or delete legacy cache?",
                  options: ["Delete", "Keep"],
                  optionTokens: ["tok-del", "tok-keep"],
                  recommendation: "Delete",
                },
              ],
            }),
          },
        }),
      );
      assert.equal(chipsEl.hidden, true, "R5-H3 desktop: reordered option must clear stale selection instead of morphing to Delete");
      assert.ok(!chipsEl.textContent.includes("Delete"));
      assert.equal(nudgeInput.value, "Preserve audit history", "R5-H3 desktop: text draft must be preserved");
      assert.equal(noticeEl.hidden, false);
      assert.ok(noticeEl.textContent.includes("Options changed for u1"));

      // Reselect "Keep" (now index 1) -> outgoing payload carries immutable optionToken "tok-keep"!
      findButtonByText(bodyEl, "Keep").click();
      sentDiscussion.length = 0;
      nudgeSendBtn.click();
      const nudgeAction = sentDiscussion.find((a) => a.action === "nudge");
      assert.ok(nudgeAction);
      assertJsonEqual(nudgeAction.selectedOptions, [
        { decisionId: "u1", optionIndex: 1, optionToken: "tok-keep" },
      ]);
      env.window.dispatchEvent(
        new FakeCustomEvent("moe-ui-event", {
          detail: { event: "discussionNudgeResult", requestId: nudgeAction.requestId, discussionId: "disc-1", ok: true },
        }),
      );

      // R5-H4: Compacted detail has 6 of 12 decisions with optionsTruncated: true; pages return 3 each.
      const makeCompacted = (i) => ({
        id: `u${i}`,
        question: `Decision ${i}`,
        options: [`OptA-${i}...`, `OptB-${i}...`],
        optionTokens: [`ta-${i}`, `tb-${i}`],
        optionsTruncated: true,
      });
      const makeFull = (i) => ({
        id: `u${i}`,
        question: `Decision ${i}`,
        options: [`FullOptA-${i}`, `FullOptB-${i}`],
        optionTokens: [`ta-${i}`, `tb-${i}`],
        optionsTruncated: false,
      });
      env.window.dispatchEvent(
        new FakeCustomEvent("moe-ui-event", {
          detail: {
            event: "discussionDetail",
            discussion: makeDetail({
              id: "disc-1",
              summaryRevision: 6,
              decisionsTruncated: true,
              totalBatchedUserDecisions: 12,
              batchedUserDecisions: [1, 2, 3, 4, 5, 6].map(makeCompacted),
            }),
          },
        }),
      );

      // Page 1: fromIndex 0 -> returns 1..3 with nextIndex 3, hasMore true.
      sentDiscussion.length = 0;
      findButtonByText(bodyEl, "Load full decisions").click();
      const req1 = sentDiscussion.find((a) => a.action === "loadDecisions");
      assert.ok(req1);
      assert.equal(req1.fromIndex, 0);
      env.window.dispatchEvent(
        new FakeCustomEvent("moe-ui-event", {
          detail: {
            event: "discussionDecisionsPage",
            discussionId: "disc-1",
            requestId: req1.requestId,
            summaryRevision: req1.summaryRevision,
            fromIndex: 0,
            totalDecisions: 12,
            nextIndex: 3,
            hasMore: true,
            decisions: [1, 2, 3].map(makeFull),
          },
        }),
      );

      // Page 2: MUST request fromIndex 3 (NOT 0 despite u4..u6 still having optionsTruncated: true!).
      sentDiscussion.length = 0;
      const moreBtn2 = bodyEl.querySelectorAll("button").find((b) => b.textContent.includes("Load more decisions"));
      assert.ok(moreBtn2, "R5-H4 desktop: button must advance after page 1");
      moreBtn2.click();
      const req2 = sentDiscussion.find((a) => a.action === "loadDecisions");
      assert.ok(req2);
      assert.equal(req2.fromIndex, 3, "R5-H4 desktop: second page must use server nextIndex=3, not 0");
      env.window.dispatchEvent(
        new FakeCustomEvent("moe-ui-event", {
          detail: {
            event: "discussionDecisionsPage",
            discussionId: "disc-1",
            requestId: req2.requestId,
            summaryRevision: req2.summaryRevision,
            fromIndex: 3,
            totalDecisions: 12,
            nextIndex: 6,
            hasMore: true,
            decisions: [4, 5, 6].map(makeFull),
          },
        }),
      );

      // Page 3: MUST request fromIndex 6 -> returns 7..12 with hasMore false -> button disappears!
      sentDiscussion.length = 0;
      const moreBtn3 = bodyEl.querySelectorAll("button").find((b) => b.textContent.includes("Load more decisions"));
      assert.ok(moreBtn3);
      moreBtn3.click();
      const req3 = sentDiscussion.find((a) => a.action === "loadDecisions");
      assert.ok(req3);
      assert.equal(req3.fromIndex, 6, "R5-H4 desktop: third page must use server nextIndex=6");
      env.window.dispatchEvent(
        new FakeCustomEvent("moe-ui-event", {
          detail: {
            event: "discussionDecisionsPage",
            discussionId: "disc-1",
            requestId: req3.requestId,
            summaryRevision: req3.summaryRevision,
            fromIndex: 6,
            totalDecisions: 12,
            nextIndex: 12,
            hasMore: false,
            decisions: [7, 8, 9, 10, 11, 12].map(makeFull),
          },
        }),
      );
      assert.ok(bodyEl.textContent.includes("FullOptB-12"), "all 12 decisions must render after multi-page pagination");
      assert.equal(
        bodyEl.querySelectorAll("button").some((b) => b.textContent.includes("Load more decisions") || b.textContent.includes("Load full decisions")),
        false,
        "load decisions button must disappear once hasMore is false",
      );
    } finally {
      env.cleanup();
    }
  }

  // --- Part B: Mobile R5-H1, R5-H3, R5-H4, R5-M5 ---
  {
    const env = createBrowserEnv(MOBILE_HTML);
    try {
      vm.runInContext(MOBILE_JS, env.ctx);
      let ws = env.sockets[0];
      ws.simulateOpen();

      const composeForm = env.document.getElementById("mobile-compose-form");
      const composeInput = env.document.getElementById("mobile-compose-input");
      const activeTitle = env.document.getElementById("mobile-active-title");
      const noticeBar = env.document.getElementById("mobile-notice-bar");
      const discBody = env.document.getElementById("mobile-discussion-body");
      const chipsEl = env.document.getElementById("mobile-discussion-chips");

      // R5-H1 Case 1: Codex agent-1 on pane 2 with draft -> agent-1 stays in queue as closed, pane 2 returns to shell!
      ws.simulateFrame(
        BRIDGE_PARENT_STATUS,
        JSON.stringify({
          type: "parent.status",
          trayKey: "anonymous:1",
          trayLabel: "tray 1",
          paneView: { focusedPane: "2" },
          panes: [
            { trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "2", busy: true, focused: true, activeTray: true, agentSessionId: "agent-1" },
          ],
          agentQueue: {
            openDiscussionId: "",
            sessions: [
              { kind: "agent", id: "agent-1", provider: "codex", providerLabel: "Codex", trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "2", state: "idle", stateLabel: "Idle" },
            ],
          },
        }),
      );
      assert.ok(activeTitle.textContent.includes("Codex"));
      composeInput.value = "only for agent-1";
      composeInput.dispatchEvent(new FakeEvent("input"));

      ws.simulateFrame(
        BRIDGE_PARENT_STATUS,
        JSON.stringify({
          type: "parent.status",
          trayKey: "anonymous:1",
          trayLabel: "tray 1",
          paneView: { focusedPane: "2" },
          panes: [
            { trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "2", busy: false, focused: true, activeTray: true },
          ],
          agentQueue: {
            openDiscussionId: "",
            sessions: [
              { kind: "agent", id: "agent-1", provider: "codex", providerLabel: "Codex", trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "2", state: "closed", stateLabel: "Closed" },
            ],
          },
        }),
      );
      assert.equal(composeInput.value, "", "R5-H1: agent-1 draft must clear when agent-1 closes and pane returns to shell");
      assert.ok(activeTitle.textContent.includes("Zsh"), `R5-H1: header must show new shell owner (got: ${activeTitle.textContent})`);
      ws.sent.length = 0;
      composeForm.dispatchEvent(new FakeEvent("submit", { bubbles: true, cancelable: true }));
      assert.equal(
        env.decodedFrames(ws).filter((f) => f.kind === BROWSER_PANE_INPUT || (f.kind === BROWSER_AGENT_ACTION && f.json?.action === "injectPrompt")).length,
        0,
        "R5-H1 + R6-H1: involuntary agent exit returning to shell must emit zero injectPrompt and zero PANE_INPUT",
      );

      // R5-H1 Case 2: Explicitly select agent-1 as live via Agents sheet, type draft, then agent-1 closes and Agy agent-2 takes pane 2!
      ws.simulateFrame(
        BRIDGE_PARENT_STATUS,
        JSON.stringify({
          type: "parent.status",
          trayKey: "anonymous:1",
          trayLabel: "tray 1",
          paneView: { focusedPane: "2" },
          panes: [
            { trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "2", busy: true, focused: true, activeTray: true, agentSessionId: "agent-1" },
          ],
          agentQueue: {
            openDiscussionId: "",
            sessions: [
              { kind: "agent", id: "agent-1", provider: "codex", providerLabel: "Codex", trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "2", state: "idle", stateLabel: "Idle" },
            ],
          },
        }),
      );
      env.document.getElementById("mobile-queue-btn").click();
      const queueList = env.document.getElementById("mobile-queue-list");
      const codexCard = queueList.children.find((el) => el.textContent.includes("Codex"));
      assert.ok(codexCard, "expected Codex card in mobile queue sheet");
      codexCard.click();
      assert.ok(activeTitle.textContent.includes("Codex"));
      composeInput.value = "only for agent-1";
      composeInput.dispatchEvent(new FakeEvent("input"));

      ws.simulateFrame(
        BRIDGE_PARENT_STATUS,
        JSON.stringify({
          type: "parent.status",
          trayKey: "anonymous:1",
          trayLabel: "tray 1",
          paneView: { focusedPane: "2" },
          panes: [
            { trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "2", busy: true, focused: true, activeTray: true, agentSessionId: "agent-2" },
          ],
          agentQueue: {
            openDiscussionId: "",
            sessions: [
              { kind: "agent", id: "agent-1", provider: "codex", providerLabel: "Codex", trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "2", state: "closed", stateLabel: "Closed" },
              { kind: "agent", id: "agent-2", provider: "antigravity", providerLabel: "Agy", trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "2", state: "idle", stateLabel: "Idle" },
            ],
          },
        }),
      );
      assert.equal(composeInput.value, "", "R5-H1: agent-1 draft must clear when replacement Agy agent-2 takes pane 2");
      assert.ok(activeTitle.textContent.includes("Agy"), `R5-H1: header must show new Agy owner (got: ${activeTitle.textContent})`);
      ws.sent.length = 0;
      composeForm.dispatchEvent(new FakeEvent("submit", { bubbles: true, cancelable: true }));
      assert.equal(
        env.decodedFrames(ws).filter((f) => f.kind === BROWSER_PANE_INPUT || (f.kind === BROWSER_AGENT_ACTION && f.json?.action === "injectPrompt")).length,
        0,
        "R6-H1: involuntary replacement must block submission until explicit selection",
      );

      // Explicitly select replacement Agy agent-2, then mark it interrupted!
      env.document.getElementById("mobile-queue-btn").click();
      const agyCard = queueList.children.find((el) => el.textContent.includes("Agy"));
      assert.ok(agyCard, "expected Agy card in mobile queue sheet");
      agyCard.click();

      // R5-H1 Case 3: Interrupted agent session MUST block both injectPrompt AND raw pane input!
      ws.simulateFrame(
        BRIDGE_PARENT_STATUS,
        JSON.stringify({
          type: "parent.status",
          trayKey: "anonymous:1",
          trayLabel: "tray 1",
          paneView: { focusedPane: "2" },
          panes: [
            { trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "2", busy: false, focused: true, activeTray: true, agentSessionId: "agent-2" },
          ],
          agentQueue: {
            openDiscussionId: "",
            sessions: [
              { kind: "agent", id: "agent-2", provider: "antigravity", providerLabel: "Agy", trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "2", state: "action", stateLabel: "Action", reason: "Interrupted" },
              { kind: "discussion", id: "disc-1", topic: "Storage engine", state: "unread", stateLabel: "Unread", summaryRevision: 4, turnCount: 2 },
              { kind: "discussion", id: "disc-2", topic: "Auth overhaul", state: "unread", stateLabel: "Unread", summaryRevision: 2, turnCount: 1 },
            ],
          },
        }),
      );
      composeInput.value = "blocked interrupted prompt";
      composeInput.dispatchEvent(new FakeEvent("input"));
      ws.sent.length = 0;
      composeForm.dispatchEvent(new FakeEvent("submit", { bubbles: true, cancelable: true }));
      assert.equal(
        env.decodedFrames(ws).filter((f) => f.kind === BROWSER_PANE_INPUT || (f.kind === BROWSER_AGENT_ACTION && f.json?.action === "injectPrompt")).length,
        0,
        "R5-H1: interrupted agent must block both injectPrompt and raw pane input",
      );
      assert.equal(composeInput.value, "blocked interrupted prompt");
      assert.ok(noticeBar.textContent.includes("closed or interrupted"));

      // R5-H3 + R5-H4 + R5-M5 on Mobile: open disc-1, select "Keep" with optionToken, test reorder,
      // multi-page cursor, AND minimal statusTruncated reconnect!
      ws.simulateFrame(BRIDGE_UI_EVENT, JSON.stringify({ event: "openDiscussion", discussionId: "disc-1" }));
      ws.simulateFrame(
        BRIDGE_UI_EVENT,
        JSON.stringify({
          event: "discussionDetail",
          discussion: makeDetail({
            id: "disc-1",
            summaryRevision: 4,
            batchedUserDecisions: [
              {
                id: "u1",
                question: "Keep or delete legacy cache?",
                options: ["Keep", "Delete"],
                optionTokens: ["tok-keep", "tok-del"],
                recommendation: "Keep",
              },
            ],
          }),
        }),
      );
      findButtonByText(discBody, "Keep").click();
      composeInput.value = "Mobile audit note";
      composeInput.dispatchEvent(new FakeEvent("input"));

      // Reorder -> stale chip cleared, draft preserved!
      ws.simulateFrame(
        BRIDGE_UI_EVENT,
        JSON.stringify({
          event: "discussionDetail",
          discussion: makeDetail({
            id: "disc-1",
            summaryRevision: 5,
            batchedUserDecisions: [
              {
                id: "u1",
                question: "Keep or delete legacy cache?",
                options: ["Delete", "Keep"],
                optionTokens: ["tok-del", "tok-keep"],
                recommendation: "Delete",
              },
            ],
          }),
        }),
      );
      assert.equal(chipsEl.hidden, true, "R5-H3 mobile: reordered option must clear stale selection");
      assert.equal(composeInput.value, "Mobile audit note", "R5-H3 mobile: draft must be preserved");
      assert.ok(noticeBar.textContent.includes("Options changed for u1"));

      // R5-H4 on Mobile: 6 of 12 decisions compacted -> multi-page cursor advances 0 -> 3 -> 6!
      const makeCompacted = (i) => ({
        id: `u${i}`,
        question: `Decision ${i}`,
        options: [`OptA-${i}...`, `OptB-${i}...`],
        optionTokens: [`ta-${i}`, `tb-${i}`],
        optionsTruncated: true,
      });
      const makeFull = (i) => ({
        id: `u${i}`,
        question: `Decision ${i}`,
        options: [`FullOptA-${i}`, `FullOptB-${i}`],
        optionTokens: [`ta-${i}`, `tb-${i}`],
        optionsTruncated: false,
      });
      ws.simulateFrame(
        BRIDGE_UI_EVENT,
        JSON.stringify({
          event: "discussionDetail",
          discussion: makeDetail({
            id: "disc-1",
            summaryRevision: 6,
            decisionsTruncated: true,
            totalBatchedUserDecisions: 12,
            batchedUserDecisions: [1, 2, 3, 4, 5, 6].map(makeCompacted),
          }),
        }),
      );
      ws.sent.length = 0;
      findButtonByText(discBody, "Load full decisions").click();
      const mReq1 = env.decodedFrames(ws).find((f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "loadDecisions");
      assert.ok(mReq1);
      assert.equal(mReq1.json.fromIndex, 0);
      ws.simulateFrame(
        BRIDGE_UI_EVENT,
        JSON.stringify({
          event: "discussionDecisionsPage",
          discussionId: "disc-1",
          requestId: mReq1.json.requestId,
          summaryRevision: mReq1.json.summaryRevision,
          fromIndex: 0,
          totalDecisions: 12,
          nextIndex: 3,
          hasMore: true,
          decisions: [1, 2, 3].map(makeFull),
        }),
      );
      ws.sent.length = 0;
      const mMore2 = discBody.querySelectorAll("button").find((b) => b.textContent.includes("Load more decisions"));
      assert.ok(mMore2);
      mMore2.click();
      const mReq2 = env.decodedFrames(ws).find((f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "loadDecisions");
      assert.ok(mReq2);
      assert.equal(mReq2.json.fromIndex, 3, "R5-H4 mobile: second page must request fromIndex=3, not 0");
      ws.simulateFrame(
        BRIDGE_UI_EVENT,
        JSON.stringify({
          event: "discussionDecisionsPage",
          discussionId: "disc-1",
          requestId: mReq2.json.requestId,
          summaryRevision: mReq2.json.summaryRevision,
          fromIndex: 3,
          totalDecisions: 12,
          nextIndex: 12,
          hasMore: false,
          decisions: [4, 5, 6, 7, 8, 9, 10, 11, 12].map(makeFull),
        }),
      );
      assert.ok(discBody.textContent.includes("FullOptA-12"));

      // Select FullOptA-1 on disc-1 + keep text draft, then test R5-M5 minimal statusTruncated reconnect!
      findButtonByText(discBody, "FullOptA-1").click();
      composeInput.value = "Survive minimal reconnect";
      composeInput.dispatchEvent(new FakeEvent("input"));
      assert.equal(chipsEl.hidden, false);

      const prevCount = env.sockets.length;
      ws.simulateClose();
      for (let i = 0; i < 20 && env.sockets.length === prevCount; ++i) {
        await new Promise((resolve) => setTimeout(resolve, 15));
      }
      assert.ok(env.sockets.length > prevCount);
      ws = env.sockets[env.sockets.length - 1];
      ws.simulateOpen();

      // Deliver minimal ParentStatusSerializer fallback (statusTruncated: true, NO agentQueue, NO panes)!
      ws.simulateFrame(
        BRIDGE_PARENT_STATUS,
        JSON.stringify({
          type: "parent.status",
          commandMode: false,
          trayKey: "",
          trayLabel: "",
          statusTruncated: true,
          overlay: "none",
          paneMode: "none",
          paneSelectedNodes: 0,
        }),
      );
      assert.equal(env.document.getElementById("mobile-discussion-view").hidden, false, "R5-M5: minimal statusTruncated must NOT evict disc-1");
      assert.equal(chipsEl.hidden, false, "R5-M5: structured selection chip must survive minimal statusTruncated frame");
      assert.equal(composeInput.value, "Survive minimal reconnect");

      // Now deliver complete status with openDiscussionId: "disc-2" -> reconciles to disc-2!
      ws.simulateFrame(
        BRIDGE_PARENT_STATUS,
        JSON.stringify({
          type: "parent.status",
          trayKey: "anonymous:1",
          trayLabel: "tray 1",
          panes: [],
          agentQueue: {
            openDiscussionId: "disc-2",
            sessionsTruncated: false,
            sessions: [
              { kind: "discussion", id: "disc-1", topic: "Storage engine", state: "unread", stateLabel: "Unread", summaryRevision: 6, turnCount: 2 },
              { kind: "discussion", id: "disc-2", topic: "Auth overhaul", state: "unread", stateLabel: "Unread", summaryRevision: 2, turnCount: 1 },
            ],
          },
        }),
      );
      assert.ok(activeTitle.textContent.includes("Auth overhaul"), "R5-M5: must reconcile to disc-2 on first complete status");

      // Return explicitly to disc-1 via Queue -> BOTH text draft AND structured chip MUST survive!
      selectMobileQueueItem(env, "Storage engine");
      assert.equal(composeInput.value, "Survive minimal reconnect", "R5-M5: text draft must survive return to disc-1");
      assert.equal(chipsEl.hidden, false, "R5-M5: structured selection chip must survive minimal reconnect + reconciliation");
      assert.ok(chipsEl.textContent.includes("u1"));
    } finally {
      env.cleanup();
    }
  }
}

// ---------------------------------------------------------------------------
// 10. Round 6 Hardening Regressions (R6-H1, R6-H3, R6-H4, R6-H5, R6-H7, R6-M4)
// ---------------------------------------------------------------------------
async function testDesktopAndMobileRound6Hardening() {
  const BROWSER_AGENT_ACTION = "B";
  const makeCompacted = (i) => ({
    id: `u${i}`,
    question: `Question ${i}`,
    options: [`ShortA-${i}...`, `ShortB-${i}...`],
    optionTokens: [`tokA-${i}`, `tokB-${i}`],
    optionsTruncated: true,
    textTruncated: true,
    recommendation: `ShortA-${i}...`,
  });
  const makeFull = (i) => ({
    id: `u${i}`,
    question: `Question ${i}`,
    options: [`FullOptA-${i}`, `FullOptB-${i}`],
    optionTokens: [`tokA-${i}`, `tokB-${i}`],
    optionsTruncated: false,
    recommendation: `FullOptA-${i}`,
  });

  // --- Part A: Desktop R6-H3 (concurrent detail refresh), R6-H4 (multi-page options), R6-M4 (auxContinuation) ---
  {
    const env = createBrowserEnv(BROWSER_HTML);
    try {
      vm.runInContext(
        `${BROWSER_DISCUSSION_JS}\nwindow.__createDiscussionController = createDiscussionController;`,
        env.ctx,
      );
      const sentDiscussion = [];
      const controller = env.window.__createDiscussionController({
        getActiveOverlay: () => "none",
        getAgentQueue: () => ({ activeWorkspacePath: "/tmp/proj", activeWorkspaceIsGit: true }),
        sendDiscussionAction: (action) => {
          sentDiscussion.push(action);
          return true;
        },
        sendAgentAction: () => true,
        revealLedgerItem: () => {},
        armPendingDesktopClaim: () => {},
        focusActiveTerminal: () => {},
        onPanelStateChange: () => {},
      });
      const bodyEl = env.document.getElementById("discussion-body");
      controller.openDiscussion("disc-1");
      env.window.dispatchEvent(
        new FakeCustomEvent("moe-ui-event", {
          detail: {
            event: "discussionDetail",
            discussion: makeDetail({
              id: "disc-1",
              summaryRevision: 10,
              totalBatchedUserDecisions: 12,
              decisionsTruncated: true,
              batchedUserDecisions: [1, 2, 3, 4, 5, 6].map(makeCompacted),
            }),
          },
        }),
      );

      // Pages 1..3 sequentially (0->3->6->9)
      for (const [fromIdx, nextIdx, nums] of [[0, 3, [1, 2, 3]], [3, 6, [4, 5, 6]], [6, 9, [7, 8, 9]]]) {
        sentDiscussion.length = 0;
        const btn = bodyEl.querySelectorAll("button").find(
          (b) => b.textContent.includes("Load full decisions") || b.textContent.includes("Load more decisions"),
        );
        assert.ok(btn, `R6-H3 desktop: expected load button before fromIndex=${fromIdx}`);
        btn.click();
        const req = sentDiscussion.find((a) => a.action === "loadDecisions");
        assert.ok(req);
        assert.equal(req.fromIndex, fromIdx);
        env.window.dispatchEvent(
          new FakeCustomEvent("moe-ui-event", {
            detail: {
              event: "discussionDecisionsPage",
              discussionId: "disc-1",
              requestId: req.requestId,
              summaryRevision: req.summaryRevision,
              fromIndex: fromIdx,
              totalDecisions: 12,
              nextIndex: nextIdx,
              hasMore: true,
              decisions: nums.map(makeFull),
            },
          }),
        );
      }

      // Request Page 4 (fromIndex: 9), then deliver a CONCURRENT same-revision compacted detail BEFORE Page 4 arrives!
      sentDiscussion.length = 0;
      const btn4 = bodyEl.querySelectorAll("button").find((b) => b.textContent.includes("Load more decisions"));
      assert.ok(btn4);
      btn4.click();
      const req4 = sentDiscussion.find((a) => a.action === "loadDecisions");
      assert.ok(req4);
      assert.equal(req4.fromIndex, 9);

      env.window.dispatchEvent(
        new FakeCustomEvent("moe-ui-event", {
          detail: {
            event: "discussionDetail",
            discussion: makeDetail({
              id: "disc-1",
              summaryRevision: 10,
              totalBatchedUserDecisions: 12,
              decisionsTruncated: true,
              batchedUserDecisions: [1, 2, 3, 4, 5, 6].map(makeCompacted),
            }),
          },
        }),
      );
      assert.ok(bodyEl.textContent.includes("FullOptA-7"), "R6-H3 desktop: concurrent same-revision detail must NOT discard already-loaded u7..u9");
      assert.ok(bodyEl.textContent.includes("FullOptA-1"), "R6-H3 desktop: concurrent same-revision detail must NOT downgrade u1..u6 to compacted");

      // Now deliver Page 4 -> ALL 12 decisions (u1..u12) with full options MUST remain rendered and button disappears!
      env.window.dispatchEvent(
        new FakeCustomEvent("moe-ui-event", {
          detail: {
            event: "discussionDecisionsPage",
            discussionId: "disc-1",
            requestId: req4.requestId,
            summaryRevision: req4.summaryRevision,
            fromIndex: 9,
            totalDecisions: 12,
            nextIndex: 12,
            hasMore: false,
            decisions: [10, 11, 12].map(makeFull),
          },
        }),
      );
      for (let i = 1; i <= 12; ++i) {
        assert.ok(bodyEl.textContent.includes(`FullOptA-${i}`), `R6-H3 desktop: missing FullOptA-${i} after concurrent refresh + page 4`);
        assert.ok(bodyEl.textContent.includes(`FullOptB-${i}`), `R6-H3 desktop: missing FullOptB-${i} after concurrent refresh + page 4`);
      }
      assert.equal(
        bodyEl.querySelectorAll("button").some((b) => b.textContent.includes("Load more decisions") || b.textContent.includes("Load full decisions")),
        false,
        "R6-H3 desktop: button must disappear once all 12 decisions are contiguously covered",
      );

      // Newer summaryRevision MUST invalidate in-flight older-revision page requests!
      env.window.dispatchEvent(
        new FakeCustomEvent("moe-ui-event", {
          detail: {
            event: "discussionDetail",
            discussion: makeDetail({
              id: "disc-1",
              summaryRevision: 11,
              totalBatchedUserDecisions: 1,
              decisionsTruncated: true,
              batchedUserDecisions: [
                {
                  id: "u-big",
                  question: "Choose from 4 large choices",
                  options: ["Choice-0-short..."],
                  optionTokens: ["tok-0"],
                  optionsTruncated: true,
                  optionStartIndex: 0,
                  totalOptions: 4,
                  recommendation: "Choice-0",
                },
              ],
            }),
          },
        }),
      );
      sentDiscussion.length = 0;
      const optBtn1 = bodyEl.querySelectorAll("button").find((b) => b.textContent.includes("Load full decisions"));
      assert.ok(optBtn1);
      optBtn1.click();
      const optReq1 = sentDiscussion.find((a) => a.action === "loadDecisions");
      assert.ok(optReq1);
      assert.equal(optReq1.fromIndex, 0);

      // R6-H4: Deliver option chunk 1 (indices 0..1, nextOptionIndex=2), then chunk 2 (indices 2..3)!
      env.window.dispatchEvent(
        new FakeCustomEvent("moe-ui-event", {
          detail: {
            event: "discussionDecisionsPage",
            discussionId: "disc-1",
            requestId: optReq1.requestId,
            summaryRevision: optReq1.summaryRevision,
            fromIndex: 0,
            fromOptionIndex: 0,
            totalDecisions: 1,
            nextIndex: 0,
            nextOptionIndex: 2,
            hasMore: true,
            decisions: [
              {
                id: "u-big",
                question: "Choose from 4 large choices",
                options: ["Choice-0", "Choice-1"],
                optionTokens: ["tok-0", "tok-1"],
                optionStartIndex: 0,
                totalOptions: 4,
                optionsTruncated: true,
                recommendation: "Choice-0",
              },
            ],
          },
        }),
      );
      sentDiscussion.length = 0;
      const optBtn2 = bodyEl.querySelectorAll("button").find((b) => b.textContent.includes("Load more options"));
      assert.ok(optBtn2, "R6-H4 desktop: expected Load more options button");
      optBtn2.click();
      const optReq2 = sentDiscussion.find((a) => a.action === "loadDecisions");
      assert.ok(optReq2);
      assert.equal(optReq2.fromIndex, 0);
      assert.equal(optReq2.fromOptionIndex, 2);

      env.window.dispatchEvent(
        new FakeCustomEvent("moe-ui-event", {
          detail: {
            event: "discussionDecisionsPage",
            discussionId: "disc-1",
            requestId: optReq2.requestId,
            summaryRevision: optReq2.summaryRevision,
            fromIndex: 0,
            fromOptionIndex: 2,
            totalDecisions: 1,
            nextIndex: 1,
            nextOptionIndex: 0,
            hasMore: false,
            decisions: [
              {
                id: "u-big",
                question: "Choose from 4 large choices",
                options: ["Choice-2", "Choice-3"],
                optionTokens: ["tok-2", "tok-3"],
                optionStartIndex: 2,
                totalOptions: 4,
                optionsTruncated: false,
                recommendation: "Choice-0",
              },
            ],
          },
        }),
      );
      for (const label of ["Choice-0", "Choice-1", "Choice-2", "Choice-3"]) {
        assert.ok(findButtonByText(bodyEl, label), `R6-H4 desktop: missing choice ${label}`);
      }
      findButtonByText(bodyEl, "Choice-3").click();
      sentDiscussion.length = 0;
      env.document.getElementById("discussion-nudge-send").click();
      const nudgeChoice3 = sentDiscussion.find((a) => a.action === "nudge");
      assert.ok(nudgeChoice3);
      assertJsonEqual(nudgeChoice3.selectedOptions, [
        { decisionId: "u-big", optionIndex: 3, optionToken: "tok-3" },
      ]);

      // R6-M4: Transcript auxContinuation streaming renders full metadata & diagnostics!
      env.window.dispatchEvent(
        new FakeCustomEvent("moe-ui-event", {
          detail: {
            event: "discussionDetail",
            discussion: makeDetail({ id: "disc-1", summaryRevision: 11, turnCount: 1 }),
          },
        }),
      );
      sentDiscussion.length = 0;
      env.document.getElementById("discussion-transcript-toggle").click();
      const tReq1 = sentDiscussion.find((a) => a.action === "loadTranscript");
      assert.ok(tReq1);
      env.window.dispatchEvent(
        new FakeCustomEvent("moe-ui-event", {
          detail: {
            event: "discussionTranscriptPage",
            discussionId: "disc-1",
            requestId: tReq1.requestId,
            fromIndex: 0,
            fromProseByteOffset: 0,
            fromAuxContinuation: false,
            fromAuxByteOffset: 0,
            totalTurns: 1,
            nextIndex: 0,
            nextProseByteOffset: 0,
            nextAuxContinuation: true,
            nextAuxByteOffset: 0,
            hasMore: true,
            turns: [{
              turnNumber: 1,
              burstNumber: 1,
              provider: "antigravity",
              providerLabel: "Agy",
              role: "propose",
              verdict: "propose",
              prose: "Turn prose",
              diagnosticsTruncated: true,
            }],
          },
        }),
      );
      sentDiscussion.length = 0;
      const auxBtn = bodyEl.querySelectorAll("button").find((b) => b.textContent.includes("Load remaining metadata"));
      assert.ok(auxBtn, "R6-M4 desktop: expected Load remaining metadata button");
      auxBtn.click();
      const tReq2 = sentDiscussion.find((a) => a.action === "loadTranscript");
      assert.ok(tReq2);
      assert.equal(tReq2.fromAuxContinuation, true);
      assert.equal(tReq2.fromAuxByteOffset, 0);
      env.window.dispatchEvent(
        new FakeCustomEvent("moe-ui-event", {
          detail: {
            event: "discussionTranscriptPage",
            discussionId: "disc-1",
            requestId: tReq2.requestId,
            fromIndex: 0,
            fromProseByteOffset: 0,
            fromAuxContinuation: true,
            fromAuxByteOffset: 0,
            totalTurns: 1,
            nextIndex: 1,
            nextProseByteOffset: 0,
            nextAuxContinuation: false,
            nextAuxByteOffset: 0,
            hasMore: false,
            turns: [{
              turnNumber: 1,
              burstNumber: 1,
              provider: "antigravity",
              providerLabel: "Agy",
              role: "propose",
              verdict: "propose",
              prose: "",
              auxContinuation: "[Evidence]\nFull uncompacted evidence payload",
              diagnosticsTruncated: false,
            }],
          },
        }),
      );
      assert.ok(bodyEl.textContent.includes("Full uncompacted evidence payload"), "R6-M4 desktop: full aux metadata must render");
    } finally {
      env.cleanup();
    }
  }

  // --- Part B: Full Desktop client R6-H7 (minimal statusTruncated keeps discussion open & blocks terminal input) ---
  {
    const env = createBrowserEnv(BROWSER_HTML);
    try {
      vm.runInContext(BROWSER_CLIENT_JS, env.ctx);
      await new Promise((resolve) => setImmediate(resolve));
      const ws = env.sockets[0];
      ws.simulateOpen();
      ws.simulateFrame(
        BRIDGE_PARENT_STATUS,
        JSON.stringify({
          type: "parent.status",
          trayKey: "anonymous:1",
          trayLabel: "tray 1",
          overlay: "none",
          paneMode: "none",
          paneView: {
            trayKey: "anonymous:1",
            focusedPane: "1",
            maximized: false,
            selection: null,
            move: null,
            layout: { id: "leaf-1", pane: "1" },
          },
          agentQueue: {
            openDiscussionId: "disc-1",
            sessions: [
              { kind: "discussion", id: "disc-1", topic: "Storage engine", state: "unread", stateLabel: "Unread", summaryRevision: 2, turnCount: 2 },
            ],
          },
        }),
      );
      env.flushRaf();
      const panelEl = env.document.getElementById("discussion-panel");
      const nudgeInput = env.document.getElementById("discussion-nudge-input");
      assert.equal(panelEl.hidden, false);
      nudgeInput.focus();
      assert.equal(env.document.activeElement, nudgeInput);

      // Deliver minimal statusTruncated frame (no agentQueue, no paneView) -> panel MUST stay open,
      // nudgeInput MUST stay focused, and primary/pane terminal input MUST stay completely suppressed!
      ws.simulateFrame(
        BRIDGE_PARENT_STATUS,
        JSON.stringify({
          type: "parent.status",
          commandMode: false,
          trayKey: "",
          trayLabel: "",
          statusTruncated: true,
          overlay: "none",
          paneMode: "none",
          paneSelectedNodes: 0,
        }),
      );
      env.flushRaf();
      assert.equal(panelEl.hidden, false, "R6-H7: minimal statusTruncated must NOT close desktop discussion panel");
      assert.equal(env.document.activeElement, nudgeInput, "R6-H7: minimal statusTruncated must NOT steal focus from nudge input");
      ws.sent.length = 0;
      env.terminals[0].emitData("after");
      if (env.terminals.length > 1) {
        env.terminals[1].emitData("after");
      }
      assert.equal(
        env.decodedFrames(ws).filter((f) => f.kind === BROWSER_TERMINAL_INPUT || f.kind === BROWSER_PANE_INPUT).length,
        0,
        "R6-H7: minimal statusTruncated must NOT restore terminal input forwarding while discussion is open",
      );
    } finally {
      env.cleanup();
    }
  }

  // --- Part C: Mobile R6-H1 (saved destination draft & missing pane), R6-H5 (late handoff), R6-H3/H4/M4 ---
  {
    const env = createBrowserEnv(MOBILE_HTML);
    try {
      vm.runInContext(MOBILE_JS, env.ctx);
      const ws = env.sockets[0];
      ws.simulateOpen();

      const composeForm = env.document.getElementById("mobile-compose-form");
      const composeInput = env.document.getElementById("mobile-compose-input");
      const activeTitle = env.document.getElementById("mobile-active-title");
      const discBody = env.document.getElementById("mobile-discussion-body");
      const queueList = env.document.getElementById("mobile-queue-list");
      const queueTabs = env.document.getElementById("mobile-queue-tabs");

      // R6-H1 Scenario 1: Save shell draft on pane 2 -> attach Codex agent-1 with private draft ->
      // Codex closes and pane 2 returns to shell -> composer clears, submit emits ZERO PANE_INPUT
      // (neither saved shell draft nor raw Enter) and ZERO injectPrompt!
      ws.simulateFrame(
        BRIDGE_PARENT_STATUS,
        JSON.stringify({
          type: "parent.status",
          trayKey: "anonymous:1",
          trayLabel: "tray 1",
          paneView: { focusedPane: "2" },
          panes: [
            { trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "2", busy: false, focused: true, activeTray: true },
          ],
          agentQueue: { openDiscussionId: "", sessions: [] },
        }),
      );
      composeInput.value = "echo saved-shell-draft";
      composeInput.dispatchEvent(new FakeEvent("input"));

      // Attach Codex agent-1 to pane 2, explicitly select it, and enter private draft.
      ws.simulateFrame(
        BRIDGE_PARENT_STATUS,
        JSON.stringify({
          type: "parent.status",
          trayKey: "anonymous:1",
          trayLabel: "tray 1",
          paneView: { focusedPane: "2" },
          panes: [
            { trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "2", busy: true, focused: true, activeTray: true, agentSessionId: "agent-1" },
          ],
          agentQueue: {
            openDiscussionId: "",
            sessions: [
              { kind: "agent", id: "agent-1", provider: "codex", providerLabel: "Codex", trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "2", state: "idle", stateLabel: "Idle" },
            ],
          },
        }),
      );
      env.document.getElementById("mobile-queue-btn").click();
      queueTabs.querySelectorAll("button").find((b) => b.dataset.tab === "agents").click();
      queueList.children.find((el) => el.textContent.includes("Codex")).click();
      composeInput.value = "private codex draft";
      composeInput.dispatchEvent(new FakeEvent("input"));

      // Close Codex and return pane 2 to shell!
      ws.simulateFrame(
        BRIDGE_PARENT_STATUS,
        JSON.stringify({
          type: "parent.status",
          trayKey: "anonymous:1",
          trayLabel: "tray 1",
          paneView: { focusedPane: "2" },
          panes: [
            { trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "2", busy: false, focused: true, activeTray: true },
          ],
          agentQueue: {
            openDiscussionId: "",
            sessions: [
              { kind: "agent", id: "agent-1", provider: "codex", providerLabel: "Codex", trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "2", state: "closed", stateLabel: "Closed" },
            ],
          },
        }),
      );
      assert.equal(composeInput.value, "", "R6-H1: must NOT auto-restore saved shell draft on involuntary agent exit");
      assert.ok(activeTitle.textContent.includes("Session ended"));
      ws.sent.length = 0;
      composeForm.dispatchEvent(new FakeEvent("submit", { bubbles: true, cancelable: true }));
      assert.equal(
        env.decodedFrames(ws).filter((f) => f.kind === BROWSER_PANE_INPUT || (f.kind === BROWSER_AGENT_ACTION && f.json?.action === "injectPrompt")).length,
        0,
        "R6-H1: submit after involuntary exit to shell must emit ZERO PANE_INPUT and ZERO injectPrompt",
      );

      // Explicitly select pane 2 in Panes tab -> saved shell draft restores and submits cleanly!
      env.document.getElementById("mobile-queue-btn").click();
      queueTabs.querySelectorAll("button").find((b) => b.dataset.tab === "panes").click();
      queueList.children.find((el) => el.textContent.includes("pane 2")).click();
      assert.equal(composeInput.value, "echo saved-shell-draft", "R6-H1: explicit pane selection must restore shell draft");
      ws.sent.length = 0;
      composeForm.dispatchEvent(new FakeEvent("submit", { bubbles: true, cancelable: true }));
      assert.equal(
        env.decodedFrames(ws).filter((f) => f.kind === BROWSER_PANE_INPUT).length,
        1,
        "R6-H1: explicit pane selection allows submitting restored shell draft",
      );

      // R6-H1 Scenario 2: Replacement agent with saved draft must NOT be auto-submitted either!
      ws.simulateFrame(
        BRIDGE_PARENT_STATUS,
        JSON.stringify({
          type: "parent.status",
          trayKey: "anonymous:1",
          trayLabel: "tray 1",
          paneView: { focusedPane: "2" },
          panes: [
            { trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "2", busy: true, focused: true, activeTray: true, agentSessionId: "agent-1" },
            { trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "3", busy: true, focused: false, activeTray: true, agentSessionId: "agent-2" },
          ],
          agentQueue: {
            openDiscussionId: "",
            sessions: [
              { kind: "agent", id: "agent-1", provider: "codex", providerLabel: "Codex", trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "2", state: "idle", stateLabel: "Idle" },
              { kind: "agent", id: "agent-2", provider: "antigravity", providerLabel: "Agy", trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "3", state: "idle", stateLabel: "Idle" },
            ],
          },
        }),
      );
      // Save draft for agent-2, then switch to agent-1!
      env.document.getElementById("mobile-queue-btn").click();
      queueTabs.querySelectorAll("button").find((b) => b.dataset.tab === "agents").click();
      queueList.children.find((el) => el.textContent.includes("Agy")).click();
      composeInput.value = "saved OTHER agent message";
      composeInput.dispatchEvent(new FakeEvent("input"));
      env.document.getElementById("mobile-queue-btn").click();
      queueList.children.find((el) => el.textContent.includes("Codex")).click();
      composeInput.value = "only for codex";
      composeInput.dispatchEvent(new FakeEvent("input"));

      // Close Codex and let Agy agent-2 take pane 2!
      ws.simulateFrame(
        BRIDGE_PARENT_STATUS,
        JSON.stringify({
          type: "parent.status",
          trayKey: "anonymous:1",
          trayLabel: "tray 1",
          paneView: { focusedPane: "2" },
          panes: [
            { trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "2", busy: true, focused: true, activeTray: true, agentSessionId: "agent-2" },
          ],
          agentQueue: {
            openDiscussionId: "",
            sessions: [
              { kind: "agent", id: "agent-1", provider: "codex", providerLabel: "Codex", trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "2", state: "closed", stateLabel: "Closed" },
              { kind: "agent", id: "agent-2", provider: "antigravity", providerLabel: "Agy", trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "2", state: "idle", stateLabel: "Idle" },
            ],
          },
        }),
      );
      assert.equal(composeInput.value, "", "R6-H1: must NOT auto-restore replacement agent draft on involuntary ownership swap");
      ws.sent.length = 0;
      composeForm.dispatchEvent(new FakeEvent("submit", { bubbles: true, cancelable: true }));
      assert.equal(
        env.decodedFrames(ws).filter((f) => f.kind === BROWSER_PANE_INPUT || (f.kind === BROWSER_AGENT_ACTION && f.json?.action === "injectPrompt")).length,
        0,
        "R6-H1: submit after involuntary replacement must emit ZERO frames",
      );

      // R6-H1 Scenario 3: Explicitly select agent-2, then remove its pane while session row stays idle -> MUST block injectPrompt!
      env.document.getElementById("mobile-queue-btn").click();
      queueList.children.find((el) => el.textContent.includes("Agy")).click();
      assert.equal(composeInput.value, "saved OTHER agent message");
      ws.simulateFrame(
        BRIDGE_PARENT_STATUS,
        JSON.stringify({
          type: "parent.status",
          trayKey: "anonymous:1",
          trayLabel: "tray 1",
          panes: [],
          agentQueue: {
            openDiscussionId: "",
            sessions: [
              { kind: "agent", id: "agent-2", provider: "antigravity", providerLabel: "Agy", trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "2", state: "idle", stateLabel: "Idle" },
              { kind: "discussion", id: "disc-1", topic: "Old handoff", state: "unread", stateLabel: "Unread", summaryRevision: 4, turnCount: 2 },
              { kind: "discussion", id: "disc-2", topic: "New selection", state: "unread", stateLabel: "Unread", summaryRevision: 1, turnCount: 1 },
            ],
          },
        }),
      );
      ws.sent.length = 0;
      composeForm.dispatchEvent(new FakeEvent("submit", { bubbles: true, cancelable: true }));
      assert.equal(
        env.decodedFrames(ws).filter((f) => f.kind === BROWSER_PANE_INPUT || (f.kind === BROWSER_AGENT_ACTION && f.json?.action === "injectPrompt")).length,
        0,
        "R6-H1: surviving session row with missing pane MUST block injectPrompt and PANE_INPUT",
      );

      // R6-H5: Mobile submits handoff for disc-1 -> switches to disc-2 -> late handoffResult(ok=true, agent-9)
      // + status with agent-9 MUST NOT yank Mobile away from disc-2!
      ws.simulateFrame(BRIDGE_UI_EVENT, JSON.stringify({ event: "openDiscussion", discussionId: "disc-1" }));
      ws.simulateFrame(
        BRIDGE_UI_EVENT,
        JSON.stringify({
          event: "discussionDetail",
          discussion: makeDetail({ id: "disc-1", topic: "Old handoff", summaryRevision: 4, handoffEligible: true, handoffPromptPreview: "Ship old\n" }),
        }),
      );
      findButtonByText(env.document.getElementById("mobile-discussion-bar"), "Hand off").click();
      ws.sent.length = 0;
      env.document.getElementById("mobile-handoff-submit-btn").click();
      const hoAction = env.decodedFrames(ws).find((f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "handoff");
      assert.ok(hoAction && hoAction.json.requestId);

      // Switch to disc-2 BEFORE handoff result arrives!
      ws.simulateFrame(BRIDGE_UI_EVENT, JSON.stringify({ event: "openDiscussion", discussionId: "disc-2" }));
      ws.simulateFrame(
        BRIDGE_UI_EVENT,
        JSON.stringify({
          event: "discussionDetail",
          discussion: makeDetail({ id: "disc-2", topic: "New selection", summaryRevision: 1 }),
        }),
      );
      assert.ok(activeTitle.textContent.includes("Discuss \u00b7 New selection"));

      // Deliver late handoffResult(ok=true) for disc-1 + status with agent-9!
      ws.simulateFrame(
        BRIDGE_UI_EVENT,
        JSON.stringify({
          event: "discussionHandoffResult",
          requestId: hoAction.json.requestId,
          discussionId: "disc-1",
          ok: true,
          sessionId: "agent-9",
        }),
      );
      ws.simulateFrame(
        BRIDGE_PARENT_STATUS,
        JSON.stringify({
          type: "parent.status",
          trayKey: "anonymous:1",
          trayLabel: "tray 1",
          panes: [
            { trayKey: "anonymous:1", trayLabel: "One", paneId: "9", busy: true, focused: true, activeTray: true, agentSessionId: "agent-9" },
          ],
          agentQueue: {
            openDiscussionId: "disc-2",
            sessions: [
              { kind: "agent", id: "agent-9", provider: "codex", providerLabel: "codex", trayKey: "anonymous:1", trayLabel: "One", paneId: "9", state: "working", stateLabel: "Working" },
              { kind: "discussion", id: "disc-1", topic: "Old handoff", state: "idle", stateLabel: "Idle", summaryRevision: 4, turnCount: 2, boundImplementerSessionId: "agent-9" },
              { kind: "discussion", id: "disc-2", topic: "New selection", state: "unread", stateLabel: "Unread", summaryRevision: 1, turnCount: 1 },
            ],
          },
        }),
      );
      assert.ok(
        activeTitle.textContent.includes("Discuss \u00b7 New selection"),
        `R6-H5 mobile: late handoff result for disc-1 must NOT hijack focus from disc-2 (got: ${activeTitle.textContent})`,
      );

      // R6-H3 + R6-H4 on Mobile: concurrent same-revision detail during Page 4 + multi-page options!
      ws.simulateFrame(
        BRIDGE_UI_EVENT,
        JSON.stringify({
          event: "discussionDetail",
          discussion: makeDetail({
            id: "disc-2",
            topic: "New selection",
            summaryRevision: 10,
            totalBatchedUserDecisions: 12,
            decisionsTruncated: true,
            batchedUserDecisions: [1, 2, 3, 4, 5, 6].map(makeCompacted),
          }),
        }),
      );
      for (const [fromIdx, nextIdx, nums] of [[0, 3, [1, 2, 3]], [3, 6, [4, 5, 6]], [6, 9, [7, 8, 9]]]) {
        ws.sent.length = 0;
        const btn = discBody.querySelectorAll("button").find(
          (b) => b.textContent.includes("Load full decisions") || b.textContent.includes("Load more decisions"),
        );
        assert.ok(btn);
        btn.click();
        const req = env.decodedFrames(ws).find((f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "loadDecisions");
        assert.ok(req);
        assert.equal(req.json.fromIndex, fromIdx);
        ws.simulateFrame(
          BRIDGE_UI_EVENT,
          JSON.stringify({
            event: "discussionDecisionsPage",
            discussionId: "disc-2",
            requestId: req.json.requestId,
            summaryRevision: req.json.summaryRevision,
            fromIndex: fromIdx,
            totalDecisions: 12,
            nextIndex: nextIdx,
            hasMore: true,
            decisions: nums.map(makeFull),
          }),
        );
      }
      ws.sent.length = 0;
      const mBtn4 = discBody.querySelectorAll("button").find((b) => b.textContent.includes("Load more decisions"));
      assert.ok(mBtn4);
      mBtn4.click();
      const mReq4 = env.decodedFrames(ws).find((f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "loadDecisions");
      assert.ok(mReq4);
      assert.equal(mReq4.json.fromIndex, 9);

      // Concurrent same-revision compacted detail before Page 4 arrives!
      ws.simulateFrame(
        BRIDGE_UI_EVENT,
        JSON.stringify({
          event: "discussionDetail",
          discussion: makeDetail({
            id: "disc-2",
            topic: "New selection",
            summaryRevision: 10,
            totalBatchedUserDecisions: 12,
            decisionsTruncated: true,
            batchedUserDecisions: [1, 2, 3, 4, 5, 6].map(makeCompacted),
          }),
        }),
      );
      ws.simulateFrame(
        BRIDGE_UI_EVENT,
        JSON.stringify({
          event: "discussionDecisionsPage",
          discussionId: "disc-2",
          requestId: mReq4.json.requestId,
          summaryRevision: mReq4.json.summaryRevision,
          fromIndex: 9,
          totalDecisions: 12,
          nextIndex: 12,
          hasMore: false,
          decisions: [10, 11, 12].map(makeFull),
        }),
      );
      for (let i = 1; i <= 12; ++i) {
        assert.ok(discBody.textContent.includes(`FullOptA-${i}`), `R6-H3 mobile: missing FullOptA-${i}`);
      }
      assert.equal(
        discBody.querySelectorAll("button").some((b) => b.textContent.includes("Load more decisions") || b.textContent.includes("Load full decisions")),
        false,
      );

      // R6-H4 on Mobile: Multi-page option continuation merges all options & submits option index 3!
      // Explicitly select disc-2 via Queue so the earlier R6-H1 invalidation barrier is cleared.
      selectMobileQueueItem(env, "New selection");
      ws.simulateFrame(
        BRIDGE_UI_EVENT,
        JSON.stringify({
          event: "discussionDetail",
          discussion: makeDetail({
            id: "disc-2",
            topic: "New selection",
            summaryRevision: 11,
            totalBatchedUserDecisions: 1,
            decisionsTruncated: true,
            batchedUserDecisions: [
              {
                id: "u-mbig",
                question: "Choose mobile choice",
                options: ["MChoice-0-short..."],
                optionTokens: ["mtok-0"],
                optionsTruncated: true,
                optionStartIndex: 0,
                totalOptions: 4,
                recommendation: "MChoice-0",
              },
            ],
          }),
        }),
      );
      ws.sent.length = 0;
      const mOptBtn1 = discBody.querySelectorAll("button").find((b) => b.textContent.includes("Load full decisions"));
      assert.ok(mOptBtn1);
      mOptBtn1.click();
      const mOptReq1 = env.decodedFrames(ws).find((f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "loadDecisions");
      assert.ok(mOptReq1);
      ws.simulateFrame(
        BRIDGE_UI_EVENT,
        JSON.stringify({
          event: "discussionDecisionsPage",
          discussionId: "disc-2",
          requestId: mOptReq1.json.requestId,
          summaryRevision: mOptReq1.json.summaryRevision,
          fromIndex: 0,
          fromOptionIndex: 0,
          totalDecisions: 1,
          nextIndex: 0,
          nextOptionIndex: 2,
          hasMore: true,
          decisions: [
            {
              id: "u-mbig",
              question: "Choose mobile choice",
              options: ["MChoice-0", "MChoice-1"],
              optionTokens: ["mtok-0", "mtok-1"],
              optionStartIndex: 0,
              totalOptions: 4,
              optionsTruncated: true,
              recommendation: "MChoice-0",
            },
          ],
        }),
      );
      ws.sent.length = 0;
      const mOptBtn2 = discBody.querySelectorAll("button").find((b) => b.textContent.includes("Load more options"));
      assert.ok(mOptBtn2, "R6-H4 mobile: expected Load more options button");
      mOptBtn2.click();
      const mOptReq2 = env.decodedFrames(ws).find((f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "loadDecisions");
      assert.ok(mOptReq2);
      assert.equal(mOptReq2.json.fromIndex, 0);
      assert.equal(mOptReq2.json.fromOptionIndex, 2);
      ws.simulateFrame(
        BRIDGE_UI_EVENT,
        JSON.stringify({
          event: "discussionDecisionsPage",
          discussionId: "disc-2",
          requestId: mOptReq2.json.requestId,
          summaryRevision: mOptReq2.json.summaryRevision,
          fromIndex: 0,
          fromOptionIndex: 2,
          totalDecisions: 1,
          nextIndex: 1,
          nextOptionIndex: 0,
          hasMore: false,
          decisions: [
            {
              id: "u-mbig",
              question: "Choose mobile choice",
              options: ["MChoice-2", "MChoice-3"],
              optionTokens: ["mtok-2", "mtok-3"],
              optionStartIndex: 2,
              totalOptions: 4,
              optionsTruncated: false,
              recommendation: "MChoice-0",
            },
          ],
        }),
      );
      for (const label of ["MChoice-0", "MChoice-1", "MChoice-2", "MChoice-3"]) {
        assert.ok(findButtonByText(discBody, label), `R6-H4 mobile: missing choice ${label}`);
      }
      findButtonByText(discBody, "MChoice-3").click();
      ws.sent.length = 0;
      composeForm.dispatchEvent(new FakeEvent("submit", { bubbles: true, cancelable: true }));
      const mNudgeChoice3 = env.decodedFrames(ws).find((f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "nudge");
      assert.ok(mNudgeChoice3);
      assertJsonEqual(mNudgeChoice3.json.selectedOptions, [
        { decisionId: "u-mbig", optionIndex: 3, optionToken: "mtok-3" },
      ]);

      // R6-M4 on Mobile: Transcript auxContinuation streaming renders full metadata!
      ws.simulateFrame(
        BRIDGE_UI_EVENT,
        JSON.stringify({
          event: "discussionDetail",
          discussion: makeDetail({ id: "disc-2", topic: "New selection", summaryRevision: 11, turnCount: 1 }),
        }),
      );
      ws.sent.length = 0;
      const mTranscriptToggle = discBody.querySelectorAll("button").find((b) => b.textContent.includes("Show Full Transcript"));
      assert.ok(mTranscriptToggle, "R6-M4 mobile: expected Show Full Transcript button");
      mTranscriptToggle.click();
      const mTReq1 = env.decodedFrames(ws).find((f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "loadTranscript");
      assert.ok(mTReq1);
      ws.simulateFrame(
        BRIDGE_UI_EVENT,
        JSON.stringify({
          event: "discussionTranscriptPage",
          discussionId: "disc-2",
          requestId: mTReq1.json.requestId,
          fromIndex: 0,
          fromProseByteOffset: 0,
          fromAuxContinuation: false,
          fromAuxByteOffset: 0,
          totalTurns: 1,
          nextIndex: 0,
          nextProseByteOffset: 0,
          nextAuxContinuation: true,
          nextAuxByteOffset: 0,
          hasMore: true,
          turns: [{
            turnNumber: 1,
            burstNumber: 1,
            provider: "antigravity",
            providerLabel: "Agy",
            role: "propose",
            verdict: "propose",
            prose: "Mobile turn prose",
            diagnosticsTruncated: true,
          }],
        }),
      );
      ws.sent.length = 0;
      const mAuxBtn = discBody.querySelectorAll("button").find((b) => b.textContent.includes("Load remaining metadata"));
      assert.ok(mAuxBtn, "R6-M4 mobile: expected Load remaining metadata button");
      mAuxBtn.click();
      const mTReq2 = env.decodedFrames(ws).find((f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "loadTranscript");
      assert.ok(mTReq2);
      assert.equal(mTReq2.json.fromAuxContinuation, true);
      assert.equal(mTReq2.json.fromAuxByteOffset, 0);
      ws.simulateFrame(
        BRIDGE_UI_EVENT,
        JSON.stringify({
          event: "discussionTranscriptPage",
          discussionId: "disc-2",
          requestId: mTReq2.json.requestId,
          fromIndex: 0,
          fromProseByteOffset: 0,
          fromAuxContinuation: true,
          fromAuxByteOffset: 0,
          totalTurns: 1,
          nextIndex: 1,
          nextProseByteOffset: 0,
          nextAuxContinuation: false,
          nextAuxByteOffset: 0,
          hasMore: false,
          turns: [{
            turnNumber: 1,
            burstNumber: 1,
            provider: "antigravity",
            providerLabel: "Agy",
            role: "propose",
            verdict: "propose",
            prose: "",
            auxContinuation: "[Evidence]\nMobile full uncompacted evidence",
            diagnosticsTruncated: false,
          }],
        }),
      );
      assert.ok(discBody.textContent.includes("Mobile full uncompacted evidence"), "R6-M4 mobile: full aux metadata must render");
    } finally {
      env.cleanup();
    }
  }
}

// ---------------------------------------------------------------------------
// 11. Round 7 Hardening Regressions (R7-H1, R7-H3, R7-H5, R7-H6, R7-M1, R7-M2, R7-M3)
// ---------------------------------------------------------------------------
async function testDesktopAndMobileRound7Hardening() {
  const BROWSER_AGENT_ACTION = "B";
  const BROWSER_SWITCH_ANONYMOUS_TRAY = "2";

  // --- Part A: Desktop Client (R7-M1 partial queue guard + R7-H5 Esc+2 tray switch) ---
  {
    const env = createBrowserEnv(BROWSER_HTML);
    try {
      vm.runInContext(BROWSER_CLIENT_JS, env.ctx);
      await new Promise((resolve) => setImmediate(resolve));
      const ws = env.sockets[0];
      ws.simulateOpen();
      ws.simulateFrame(
        BRIDGE_PARENT_STATUS,
        JSON.stringify({
          type: "parent.status",
          trayKey: "anonymous:1",
          trayLabel: "tray 1",
          overlay: "none",
          paneMode: "none",
          paneView: {
            trayKey: "anonymous:1",
            focusedPane: "1",
            maximized: false,
            selection: null,
            move: null,
            layout: { id: "leaf-1", pane: "1" },
          },
          agentQueue: {
            openDiscussionId: "disc-1",
            sessions: [
              {
                kind: "discussion",
                id: "disc-1",
                topic: "Round 7 partial queue check",
                state: "unread",
                stateLabel: "Unread",
                summaryRevision: 3,
                turnCount: 2,
              },
            ],
          },
        }),
      );
      env.flushRaf();
      const discPanel = env.document.getElementById("discussion-panel");
      const nudgeInput = env.document.getElementById("discussion-nudge-input");
      assert.equal(discPanel.hidden, false);
      nudgeInput.focus();
      assert.equal(env.document.activeElement, nudgeInput);

      // R7-M1: Partial truncated queue frame omitting openDiscussionId MUST preserve open panel & focus!
      ws.simulateFrame(
        BRIDGE_PARENT_STATUS,
        JSON.stringify({
          type: "parent.status",
          trayKey: "anonymous:1",
          trayLabel: "tray 1",
          overlay: "none",
          paneMode: "none",
          paneView: {
            trayKey: "anonymous:1",
            focusedPane: "1",
            maximized: false,
            selection: null,
            move: null,
            layout: { id: "leaf-1", pane: "1" },
          },
          agentQueue: {
            sessionsTruncated: true,
            sessions: [],
          },
        }),
      );
      env.flushRaf();
      assert.equal(discPanel.hidden, false, "R7-M1 desktop: partial truncated queue must NOT close discussion panel");
      assert.equal(env.document.activeElement, nudgeInput, "R7-M1 desktop: partial truncated queue must preserve composer focus");
      ws.sent.length = 0;
      env.terminals[0].emitData("primary-blocked\r");
      env.terminals[1].emitData("pane-blocked\r");
      assert.equal(
        env.decodedFrames(ws).filter((f) => f.kind === BROWSER_TERMINAL_INPUT || f.kind === BROWSER_PANE_INPUT).length,
        0,
        "R7-M1 desktop: terminal inputs must stay suppressed under partial truncated queue",
      );

      // R7-H5: Esc+2 while discussion is open closes discussion panel AND switches to tray 2!
      discPanel.focus();
      ws.sent.length = 0;
      env.document.dispatchEvent(new FakeEvent("keydown", { key: "Escape", code: "Escape" }));
      env.document.dispatchEvent(new FakeEvent("keydown", { key: "2", code: "Digit2" }));
      env.document.dispatchEvent(new FakeEvent("keyup", { key: "2", code: "Digit2" }));
      env.document.dispatchEvent(new FakeEvent("keyup", { key: "Escape", code: "Escape" }));
      const frames = env.decodedFrames(ws);
      assert.ok(
        frames.some((f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "close"),
        "R7-H5 desktop: Esc+2 must emit discussion close action",
      );
      assert.ok(
        frames.some((f) => f.kind === BROWSER_SWITCH_ANONYMOUS_TRAY),
        "R7-H5 desktop: Esc+2 must emit SWITCH_ANONYMOUS_TRAY",
      );
      assert.equal(discPanel.hidden, true, "R7-H5 desktop: Esc+2 must hide discussion panel");
    } finally {
      env.cleanup();
    }
  }

  // --- Part B: Desktop Controller (R7-H3 textTruncated + byte-offset option streaming, R7-M2, R7-M3, R7-H6) ---
  {
    const env = createBrowserEnv(BROWSER_HTML);
    try {
      vm.runInContext(
        `${BROWSER_DISCUSSION_JS}\nwindow.__createDiscussionController = createDiscussionController;`,
        env.ctx,
      );
      const sentDiscussion = [];
      const controller = env.window.__createDiscussionController({
        getActiveOverlay: () => "none",
        getAgentQueue: () => ({ activeWorkspacePath: "/tmp/proj", activeWorkspaceIsGit: true }),
        sendDiscussionAction: (p) => {
          sentDiscussion.push(p);
          return true;
        },
        sendAgentAction: () => true,
        focusActiveTerminal: () => {},
        revealLedgerItem: () => {},
        armPendingDesktopClaim: () => {},
        onPanelStateChange: () => {},
      });
      const bodyEl = env.document.getElementById("discussion-body");
      const headerActions = env.document.getElementById("discussion-header-actions");
      const handoffDialog = env.document.getElementById("discussion-handoff-dialog");
      const handoffPrompt = env.document.getElementById("discussion-handoff-prompt");
      const handoffSubmit = env.document.getElementById("discussion-handoff-submit");
      const handoffError = env.document.getElementById("discussion-handoff-error");

      // R7-H3 Case 1 + R7-M3: 32 text-compacted decisions (full options) + final-turn alternative Pending badge!
      const decisions32 = [];
      for (let i = 0; i < 32; ++i) {
        decisions32.push({
          id: `u-${i}`,
          question: `Compact question ${i}...`,
          recommendation: "Opt A",
          options: ["Opt A", "Opt B"],
          optionTokens: [`tok-${i}-a`, `tok-${i}-b`],
          optionsTruncated: false,
          textTruncated: true,
        });
      }
      controller.openDiscussion("disc-r7");
      env.window.dispatchEvent(
        new FakeCustomEvent("moe-ui-event", {
          detail: {
            event: "discussionDetail",
            discussion: makeDetail({
              id: "disc-r7",
              summaryRevision: 15,
              turnCount: 2,
              points: [
                {
                  pointId: "p1",
                  title: "Storage",
                  revision: 1,
                  consensus: "controversial",
                  consensusLabel: "Controversial",
                  recommendation: "Option A",
                  stances: [
                    { provider: "antigravity", providerLabel: "Agy", stance: "support", stanceLabel: "Support", rationale: "Simple", turnNumber: 1 },
                    {
                      provider: "codex",
                      providerLabel: "Codex",
                      stance: "dissent",
                      stanceLabel: "Dissent",
                      rationale: "Prefer B",
                      alternative: "Use Option B",
                      alternativePendingProviders: [{ wire: "antigravity", label: "Agy" }],
                      turnNumber: 2,
                    },
                  ],
                },
              ],
              batchedUserDecisions: decisions32,
              totalBatchedUserDecisions: 32,
              decisionsTruncated: false,
            }),
          },
        }),
      );
      assert.ok(
        bodyEl.textContent.includes("Agy: Pending"),
        `R7-M3 desktop: final-turn alternative must show explicit Pending badge (got: ${bodyEl.textContent})`,
      );
      const loadFullBtn = bodyEl.querySelectorAll("button").find((b) => b.textContent.includes("Load full decisions"));
      assert.ok(loadFullBtn, "R7-H3 desktop: textTruncated decisions with full options must show Load full decisions button");

      // R7-H3 Case 2: Single oversized UTF-8 option streamed via optionByteOffset chunks!
      sentDiscussion.length = 0;
      loadFullBtn.click();
      const reqOpt1 = sentDiscussion.find((a) => a.action === "loadDecisions");
      assert.ok(reqOpt1);
      assert.equal(reqOpt1.fromIndex, 0);
      // Deliver chunk 1 ("caf\u00e9-" = 6 UTF-8 bytes out of 10 total bytes!) -> option MUST stay disabled!
      env.window.dispatchEvent(
        new FakeCustomEvent("moe-ui-event", {
          detail: {
            event: "discussionDecisionsPage",
            discussionId: "disc-r7",
            requestId: reqOpt1.requestId,
            summaryRevision: reqOpt1.summaryRevision,
            fromIndex: 0,
            fromOptionIndex: 0,
            fromField: "",
            fromByteOffset: 0,
            nextIndex: 0,
            nextOptionIndex: 0,
            nextField: "option",
            nextByteOffset: 6,
            totalDecisions: 1,
            hasMore: true,
            decisions: [{
              id: "u-giant",
              question: "Pick giant UTF-8 option",
              recommendation: "Full",
              options: ["caf\u00e9-"],
              optionTokens: ["tok-giant-full"],
              optionStartIndex: 0,
              totalOptions: 1,
              optionByteOffset: 0,
              optionTotalBytes: 10,
              optionsTruncated: true,
              textTruncated: false,
            }],
          },
        }),
      );
      const partialOptBtn = bodyEl.querySelectorAll("button").find((b) => b.textContent.includes("caf\u00e9-"));
      assert.ok(partialOptBtn, "R7-H3 desktop: partial option button rendered");
      assert.equal(partialOptBtn.disabled, true, "R7-H3 desktop: partial option button MUST be disabled until final chunk arrives");
      const loadRemOptBtn = bodyEl.querySelectorAll("button").find((b) => b.textContent.includes("Load remaining decision text"));
      assert.ok(loadRemOptBtn, "R7-H3 desktop: Load remaining decision text button must render");
      sentDiscussion.length = 0;
      loadRemOptBtn.click();
      const reqOpt2 = sentDiscussion.find((a) => a.action === "loadDecisions");
      assert.ok(reqOpt2);
      assert.equal(reqOpt2.fromField, "option");
      assert.equal(reqOpt2.fromByteOffset, 6);
      // Deliver chunk 2 ("TAIL" = 4 UTF-8 bytes, total 10/10) -> option enables & selects!
      env.window.dispatchEvent(
        new FakeCustomEvent("moe-ui-event", {
          detail: {
            event: "discussionDecisionsPage",
            discussionId: "disc-r7",
            requestId: reqOpt2.requestId,
            summaryRevision: reqOpt2.summaryRevision,
            fromIndex: 0,
            fromOptionIndex: 0,
            fromField: "option",
            fromByteOffset: 6,
            nextIndex: 1,
            nextOptionIndex: 0,
            nextField: "",
            nextByteOffset: 0,
            totalDecisions: 1,
            hasMore: false,
            decisions: [{
              id: "u-giant",
              question: "",
              recommendation: "",
              options: ["TAIL"],
              optionTokens: ["tok-giant-full"],
              optionStartIndex: 0,
              totalOptions: 1,
              optionByteOffset: 6,
              optionTotalBytes: 10,
              optionsTruncated: false,
              textTruncated: false,
            }],
          },
        }),
      );
      const fullOptBtn = findButtonByText(bodyEl, "caf\u00e9-TAIL");
      assert.ok(fullOptBtn, "R7-H3 desktop: full UTF-8 option text must reassemble losslessly");
      assert.equal(fullOptBtn.disabled, false, "R7-H3 desktop: completed option button must be enabled");

      // R7-M2: Ordinary unfragmented turn (NO auxContinuation) renders brief, hardBlockReason, refs, workingAssumptions!
      sentDiscussion.length = 0;
      env.document.getElementById("discussion-transcript-toggle").click();
      const tReq = sentDiscussion.find((a) => a.action === "loadTranscript");
      assert.ok(tReq);
      env.window.dispatchEvent(
        new FakeCustomEvent("moe-ui-event", {
          detail: {
            event: "discussionTranscriptPage",
            discussionId: "disc-r7",
            requestId: tReq.requestId,
            fromIndex: 0,
            fromProseByteOffset: 0,
            totalTurns: 1,
            nextIndex: 1,
            nextProseByteOffset: 0,
            hasMore: false,
            turns: [{
              turnNumber: 1,
              burstNumber: 1,
              provider: "antigravity",
              providerLabel: "Agy",
              role: "propose",
              verdict: "propose",
              prose: "Ordinary unfragmented prose",
              brief: "Turn-level executive brief",
              hardBlockReason: "Waiting on schema approval",
              disputedDecision: "p1",
              evidence: "Benchmarked 2x throughput",
              resolutionCondition: "Confirm WAL mode",
              workingAssumptions: ["Single-writer process"],
              refs: ["src/store.cc:42"],
              stderrDiagnostics: "stderr warning line",
            }],
          },
        }),
      );
      for (const expected of [
        "Turn-level executive brief",
        "Waiting on schema approval",
        "Benchmarked 2x throughput",
        "Confirm WAL mode",
        "Single-writer process",
        "src/store.cc:42",
        "stderr warning line",
      ]) {
        assert.ok(bodyEl.textContent.includes(expected), `R7-M2 desktop: ordinary turn must render ${expected}`);
      }

      // R7-H6: Embedded NUL character in handoff prompt rejected client-side with ZERO handoff action!
      findButtonByText(headerActions, "Hand off").click();
      assert.equal(handoffDialog.open, true);
      handoffPrompt.value = "first\0last";
      sentDiscussion.length = 0;
      handoffSubmit.click();
      assert.equal(
        sentDiscussion.filter((a) => a.action === "handoff").length,
        0,
        "R7-H6 desktop: embedded NUL in handoff prompt must emit zero handoff actions",
      );
      assert.equal(handoffError.hidden, false);
      assert.ok(handoffError.textContent.toLowerCase().includes("nul"));
    } finally {
      env.cleanup();
    }
  }

  // --- Part C: Mobile Client (R7-H1, R7-H3, R7-H6, R7-M1, R7-M2, R7-M3) ---
  {
    const env = createBrowserEnv(MOBILE_HTML);
    try {
      vm.runInContext(MOBILE_JS, env.ctx);
      const ws = env.sockets[0];
      ws.simulateOpen();
      const composeForm = env.document.getElementById("mobile-compose-form");
      const composeInput = env.document.getElementById("mobile-compose-input");
      const activeTitle = env.document.getElementById("mobile-active-title");
      const discBody = env.document.getElementById("mobile-discussion-body");
      const keybar = env.document.getElementById("mobile-keybar");
      const tabBtn = keybar.querySelector('button[data-key="tab"]');
      const enterBtn = keybar.querySelector('button[data-key="enter"]');
      const termSlot = env.document.getElementById("mobile-terminal-slot");
      const queueList = env.document.getElementById("mobile-queue-list");
      const queueTabs = env.document.getElementById("mobile-queue-tabs");

      // R7-H1 Case 1: busy:false pane with stale matching agentSessionId MUST block PANE_INPUT, sendInput, injectPrompt!
      ws.simulateFrame(
        BRIDGE_PARENT_STATUS,
        JSON.stringify({
          type: "parent.status",
          trayKey: "anonymous:1",
          trayLabel: "tray 1",
          paneView: { focusedPane: "2" },
          panes: [
            { trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "2", busy: false, focused: true, activeTray: true, agentSessionId: "agent-1" },
          ],
          agentQueue: {
            openDiscussionId: "",
            sessions: [
              { kind: "agent", id: "agent-1", provider: "codex", providerLabel: "Codex", trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "2", state: "idle", stateLabel: "Idle" },
            ],
          },
        }),
      );
      let nextKeybarPointerId = 1;
      const tapKeybarButton = (btn) => {
        const pointerId = nextKeybarPointerId++;
        btn.dispatchEvent(new FakeEvent("pointerdown", {
          bubbles: true,
          cancelable: true,
          isPrimary: true,
          pointerId,
          pointerType: "touch",
          clientX: 10,
          clientY: 10,
        }));
        env.window.dispatchEvent(new FakeEvent("pointerup", {
          bubbles: true,
          cancelable: true,
          isPrimary: true,
          pointerId,
          pointerType: "touch",
          clientX: 10,
          clientY: 10,
        }));
      };
      ws.sent.length = 0;
      tapKeybarButton(enterBtn);
      tapKeybarButton(tabBtn);
      composeInput.value = "should-not-run";
      composeForm.dispatchEvent(new FakeEvent("submit", { bubbles: true, cancelable: true }));
      assert.equal(
        env.decodedFrames(ws).filter((f) => f.kind === BROWSER_PANE_INPUT || (f.kind === BROWSER_AGENT_ACTION && (f.json?.action === "injectPrompt" || f.json?.action === "sendInput"))).length,
        0,
        "R7-H1 mobile: busy:false pane with matching agentSessionId must emit ZERO PANE_INPUT/sendInput/injectPrompt",
      );
      composeInput.value = "";

      // R7-H1 Case 2: Live busy:true agent routes raw keys (Tab/Enter) via session-scoped sendInput (ZERO untagged PANE_INPUT)!
      ws.simulateFrame(
        BRIDGE_PARENT_STATUS,
        JSON.stringify({
          type: "parent.status",
          trayKey: "anonymous:1",
          trayLabel: "tray 1",
          paneView: { focusedPane: "2" },
          panes: [
            { trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "2", busy: true, focused: true, activeTray: true, agentSessionId: "agent-1" },
          ],
          agentQueue: {
            openDiscussionId: "",
            sessions: [
              { kind: "agent", id: "agent-1", provider: "codex", providerLabel: "Codex", trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "2", state: "idle", stateLabel: "Idle" },
            ],
          },
        }),
      );
      ws.sent.length = 0;
      tapKeybarButton(tabBtn);
      const liveTabFrames = env.decodedFrames(ws);
      assert.equal(
        liveTabFrames.filter((f) => f.kind === BROWSER_PANE_INPUT).length,
        0,
        "R7-H1 mobile: live agent raw keys must NEVER emit untagged PANE_INPUT",
      );
      const sendInputFrame = liveTabFrames.find(
        (f) => f.kind === BROWSER_AGENT_ACTION && f.json?.action === "sendInput",
      );
      assert.ok(sendInputFrame, "R7-H1 mobile: live agent raw keys must route through session-scoped sendInput");
      assert.equal(sendInputFrame.json.sessionId, "agent-1");
      assert.equal(sendInputFrame.json.initialPrompt, "\t");

      // R7-H1 Case 4: Disconnect + reconnect with minimal statusTruncated:true (omitting agentQueue)
      // MUST block Enter/Tab/injectPrompt until full authoritative status arrives!
      const prevSockCount = env.sockets.length;
      ws.simulateClose();
      for (let i = 0; i < 60 && env.sockets.length === prevSockCount; ++i) {
        await new Promise((resolve) => setTimeout(resolve, 25));
      }
      assert.ok(env.sockets.length > prevSockCount, "R7-H1 mobile: expected reconnect socket after close");
      const ws2 = env.sockets[env.sockets.length - 1];
      ws2.simulateOpen();
      ws2.simulateFrame(
        BRIDGE_PARENT_STATUS,
        JSON.stringify({
          type: "parent.status",
          statusTruncated: true,
          trayKey: "anonymous:1",
          trayLabel: "tray 1",
        }),
      );
      ws2.sent.length = 0;
      tapKeybarButton(enterBtn);
      composeInput.value = "reconnect-draft";
      composeForm.dispatchEvent(new FakeEvent("submit", { bubbles: true, cancelable: true }));
      assert.equal(
        env.decodedFrames(ws2).filter((f) => f.kind === BROWSER_PANE_INPUT || (f.kind === BROWSER_AGENT_ACTION && (f.json?.action === "injectPrompt" || f.json?.action === "sendInput"))).length,
        0,
        "R7-H1 mobile: reconnect with minimal truncated status must block all pane/agent writes until authoritative status",
      );
      assert.equal(composeInput.value, "reconnect-draft", "R7-H1 mobile: reconnect block must preserve draft");
      // Now deliver full authoritative status with agent-1 live -> authority unlocks!
      ws2.simulateFrame(
        BRIDGE_PARENT_STATUS,
        JSON.stringify({
          type: "parent.status",
          trayKey: "anonymous:1",
          trayLabel: "tray 1",
          paneView: { focusedPane: "2" },
          panes: [
            { trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "2", busy: true, focused: true, activeTray: true, agentSessionId: "agent-1" },
          ],
          agentQueue: {
            openDiscussionId: "",
            sessions: [
              { kind: "agent", id: "agent-1", provider: "codex", providerLabel: "Codex", trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "2", state: "idle", stateLabel: "Idle" },
            ],
          },
        }),
      );
      composeInput.value = "";
      const activeWs = ws2;

      // R7-H1 Case 3: Alternate-screen touch drag AFTER destinationInvalidated MUST emit ZERO PANE_INPUT!
      const paneTerm = env.terminals.find((t) => t.element !== null) || env.terminals[0];
      assert.ok(paneTerm);
      paneTerm.buffer.active.type = "alternate";
      activeWs.simulateFrame(
        BRIDGE_PARENT_STATUS,
        JSON.stringify({
          type: "parent.status",
          trayKey: "anonymous:1",
          trayLabel: "tray 1",
          paneView: { focusedPane: "2" },
          panes: [
            { trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "2", busy: false, focused: true, activeTray: true },
          ],
          agentQueue: {
            openDiscussionId: "",
            sessions: [
              { kind: "agent", id: "agent-1", provider: "codex", providerLabel: "Codex", trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "2", state: "closed", stateLabel: "Closed" },
            ],
          },
        }),
      );
      assert.ok(activeTitle.textContent.includes("Session ended"));
      activeWs.sent.length = 0;
      termSlot.dispatchEvent(new FakeEvent("touchstart", { touches: [{ clientX: 50, clientY: 200 }] }));
      termSlot.dispatchEvent(new FakeEvent("touchmove", { touches: [{ clientX: 50, clientY: 120 }] }));
      termSlot.dispatchEvent(new FakeEvent("touchend", { touches: [] }));
      assert.equal(
        env.decodedFrames(activeWs).filter((f) => f.kind === BROWSER_PANE_INPUT || (f.kind === BROWSER_AGENT_ACTION && f.json?.action === "sendInput")).length,
        0,
        "R7-H1 mobile: alternate-screen touch drag after destinationInvalidated must emit ZERO PANE_INPUT/sendInput",
      );

      // R7-H1 Case 5: Involuntary shell -> agent attachment must NOT activate agent-2's saved draft!
      activeWs.simulateFrame(
        BRIDGE_PARENT_STATUS,
        JSON.stringify({
          type: "parent.status",
          trayKey: "anonymous:1",
          trayLabel: "tray 1",
          paneView: { focusedPane: "2" },
          panes: [
            { trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "2", busy: false, focused: true, activeTray: true },
            { trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "3", busy: true, focused: false, activeTray: true, agentSessionId: "agent-2" },
          ],
          agentQueue: {
            openDiscussionId: "",
            sessions: [
              { kind: "agent", id: "agent-2", provider: "codex", providerLabel: "Codex", trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "3", state: "idle", stateLabel: "Idle" },
            ],
          },
        }),
      );
      // Save draft on agent-2 first, then explicitly select shell pane 2.
      env.document.getElementById("mobile-queue-btn").click();
      queueTabs.querySelectorAll("button").find((b) => b.dataset.tab === "agents").click();
      queueList.children.find((el) => el.textContent.includes("Codex")).click();
      composeInput.value = "secret-agent-2-draft";
      composeInput.dispatchEvent(new FakeEvent("input"));
      env.document.getElementById("mobile-queue-btn").click();
      queueTabs.querySelectorAll("button").find((b) => b.dataset.tab === "panes").click();
      queueList.children.find((el) => el.textContent.includes("pane 2")).click();
      composeInput.value = "ls -la";
      composeInput.dispatchEvent(new FakeEvent("input"));

      // Now agent-2 involuntarily takes over pane 2!
      activeWs.simulateFrame(
        BRIDGE_PARENT_STATUS,
        JSON.stringify({
          type: "parent.status",
          trayKey: "anonymous:1",
          trayLabel: "tray 1",
          paneView: { focusedPane: "2" },
          panes: [
            { trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "2", busy: true, focused: true, activeTray: true, agentSessionId: "agent-2" },
          ],
          agentQueue: {
            openDiscussionId: "",
            sessions: [
              { kind: "agent", id: "agent-2", provider: "codex", providerLabel: "Codex", trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "2", state: "idle", stateLabel: "Idle" },
            ],
          },
        }),
      );
      assert.equal(composeInput.value, "", "R7-H1 mobile: involuntary shell->agent takeover must clear composer, not restore agent-2 draft");
      assert.ok(activeTitle.textContent.includes("Pane ownership changed"));
      activeWs.sent.length = 0;
      composeForm.dispatchEvent(new FakeEvent("submit", { bubbles: true, cancelable: true }));
      assert.equal(
        env.decodedFrames(activeWs).filter((f) => f.kind === BROWSER_PANE_INPUT || (f.kind === BROWSER_AGENT_ACTION && (f.json?.action === "injectPrompt" || f.json?.action === "sendInput"))).length,
        0,
        "R7-H1 mobile: submit after involuntary shell->agent takeover must emit ZERO frames",
      );

      // R7-M1 + R7-M2 + R7-M3 + R7-H3 + R7-H6 on Mobile Discussion View!
      activeWs.simulateFrame(
        BRIDGE_PARENT_STATUS,
        JSON.stringify({
          type: "parent.status",
          trayKey: "anonymous:1",
          trayLabel: "tray 1",
          panes: [{ trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "1", busy: false, focused: true, activeTray: true }],
          agentQueue: {
            openDiscussionId: "disc-m7",
            sessions: [
              { kind: "discussion", id: "disc-m7", topic: "Mobile R7 checks", state: "unread", stateLabel: "Unread", summaryRevision: 20, turnCount: 1 },
            ],
          },
        }),
      );
      env.document.getElementById("mobile-queue-btn").click();
      queueTabs.querySelectorAll("button").find((b) => b.dataset.tab === "agents").click();
      queueList.children.find((el) => el.textContent.includes("Mobile R7 checks")).click();
      activeWs.simulateFrame(
        BRIDGE_UI_EVENT,
        JSON.stringify({
          event: "discussionDetail",
          discussion: makeDetail({
            id: "disc-m7",
            topic: "Mobile R7 checks",
            summaryRevision: 20,
            turnCount: 1,
            workingAssumptions: ["Mobile assumption alpha"],
            currentRefs: ["src/mobile.cc:99"],
            points: [
              {
                pointId: "p1",
                title: "Protocol",
                revision: 1,
                consensus: "controversial",
                consensusLabel: "Controversial",
                recommendation: "JSON",
                stances: [
                  { provider: "antigravity", providerLabel: "Agy", stance: "support", stanceLabel: "Support", rationale: "Simple", turnNumber: 1 },
                  {
                    provider: "codex",
                    providerLabel: "Codex",
                    stance: "dissent",
                    stanceLabel: "Dissent",
                    rationale: "Prefer protobuf",
                    alternative: "Binary wire",
                    alternativePendingProviders: [{ wire: "antigravity", label: "Agy" }],
                    turnNumber: 2,
                  },
                ],
              },
            ],
            batchedUserDecisions: [{
              id: "u-m7",
              question: "Compact mobile question...",
              recommendation: "Choice A",
              options: ["Choice A"],
              optionTokens: ["mt-a"],
              totalOptions: 1,
              optionsTruncated: false,
              textTruncated: true,
            }],
            totalBatchedUserDecisions: 1,
            decisionsTruncated: false,
          }),
        }),
      );
      // R7-M1 mobile: partial truncated queue omitting openDiscussionId keeps disc-m7 open!
      activeWs.simulateFrame(
        BRIDGE_PARENT_STATUS,
        JSON.stringify({
          type: "parent.status",
          trayKey: "anonymous:1",
          trayLabel: "tray 1",
          panes: [{ trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "1", busy: false, focused: true, activeTray: true }],
          agentQueue: { sessionsTruncated: true, sessions: [] },
        }),
      );
      assert.equal(env.document.getElementById("mobile-discussion-view").hidden, false, "R7-M1 mobile: partial queue must keep discussion open");
      // R7-M2 mobile summary: workingAssumptions & currentRefs rendered!
      assert.ok(discBody.textContent.includes("Mobile assumption alpha"), "R7-M2 mobile: summary must render workingAssumptions");
      assert.ok(discBody.textContent.includes("src/mobile.cc:99"), "R7-M2 mobile: summary must render currentRefs");
      // R7-M3 mobile: explicit Pending badge alongside alternative!
      assert.ok(discBody.textContent.includes("Agy: Pending"), "R7-M3 mobile: alternative must show explicit Agy: Pending pill");
      // R7-H3 mobile: textTruncated shows Load full decisions & streams oversized option chunks!
      const mLoadFull = discBody.querySelectorAll("button").find((b) => b.textContent.includes("Load full decisions"));
      assert.ok(mLoadFull, "R7-H3 mobile: textTruncated decision must show Load full decisions");
      activeWs.sent.length = 0;
      mLoadFull.click();
      const mReq1 = env.decodedFrames(activeWs).find((f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "loadDecisions");
      assert.ok(mReq1);
      activeWs.simulateFrame(
        BRIDGE_UI_EVENT,
        JSON.stringify({
          event: "discussionDecisionsPage",
          discussionId: "disc-m7",
          requestId: mReq1.json.requestId,
          summaryRevision: mReq1.json.summaryRevision,
          fromIndex: 0,
          fromOptionIndex: 0,
          fromField: "",
          fromByteOffset: 0,
          nextIndex: 0,
          nextOptionIndex: 0,
          nextField: "option",
          nextByteOffset: 5,
          totalDecisions: 1,
          hasMore: true,
          decisions: [{
            id: "u-m7",
            question: "Full mobile question",
            recommendation: "Full",
            options: ["PART1"],
            optionTokens: ["mt-giant"],
            optionStartIndex: 0,
            totalOptions: 1,
            optionByteOffset: 0,
            optionTotalBytes: 10,
            optionsTruncated: true,
            textTruncated: false,
          }],
        }),
      );
      const mPartialBtn = discBody.querySelectorAll("button").find((b) => b.textContent.includes("PART1"));
      assert.ok(mPartialBtn && mPartialBtn.disabled === true, "R7-H3 mobile: partial option must be disabled");
      const mLoadRem = discBody.querySelectorAll("button").find((b) => b.textContent.includes("Load remaining decision text"));
      assert.ok(mLoadRem);
      activeWs.sent.length = 0;
      mLoadRem.click();
      const mReq2 = env.decodedFrames(activeWs).find((f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "loadDecisions");
      assert.ok(mReq2 && mReq2.json.fromField === "option" && mReq2.json.fromByteOffset === 5);
      activeWs.simulateFrame(
        BRIDGE_UI_EVENT,
        JSON.stringify({
          event: "discussionDecisionsPage",
          discussionId: "disc-m7",
          requestId: mReq2.json.requestId,
          summaryRevision: mReq2.json.summaryRevision,
          fromIndex: 0,
          fromOptionIndex: 0,
          fromField: "option",
          fromByteOffset: 5,
          nextIndex: 1,
          nextOptionIndex: 0,
          nextField: "",
          nextByteOffset: 0,
          totalDecisions: 1,
          hasMore: false,
          decisions: [{
            id: "u-m7",
            question: "",
            recommendation: "",
            options: ["PART2"],
            optionTokens: ["mt-giant"],
            optionStartIndex: 0,
            totalOptions: 1,
            optionByteOffset: 5,
            optionTotalBytes: 10,
            optionsTruncated: false,
            textTruncated: false,
          }],
        }),
      );
      const mFullOpt = findButtonByText(discBody, "PART1PART2");
      assert.ok(mFullOpt && mFullOpt.disabled === false, "R7-H3 mobile: full streamed option must reassemble and enable");

      // R7-M2 mobile ordinary turn metadata!
      activeWs.sent.length = 0;
      discBody.querySelectorAll("button").find((b) => b.textContent.includes("Show Full Transcript")).click();
      const mTReq = env.decodedFrames(activeWs).find((f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "loadTranscript");
      assert.ok(mTReq);
      activeWs.simulateFrame(
        BRIDGE_UI_EVENT,
        JSON.stringify({
          event: "discussionTranscriptPage",
          discussionId: "disc-m7",
          requestId: mTReq.json.requestId,
          fromIndex: 0,
          fromProseByteOffset: 0,
          totalTurns: 1,
          nextIndex: 1,
          nextProseByteOffset: 0,
          hasMore: false,
          turns: [{
            turnNumber: 1,
            burstNumber: 1,
            provider: "antigravity",
            providerLabel: "Agy",
            role: "propose",
            verdict: "propose",
            prose: "Mobile ordinary prose",
            brief: "Mobile turn brief",
            hardBlockReason: "Mobile block reason",
            disputedDecision: "p1",
            evidence: "Mobile evidence",
            resolutionCondition: "Mobile condition",
            workingAssumptions: ["Mobile turn assumption"],
            refs: ["src/turn.cc:7"],
            stderrDiagnostics: "mobile stderr line",
          }],
        }),
      );
      for (const expected of [
        "Mobile turn brief",
        "Mobile block reason",
        "Mobile evidence",
        "Mobile condition",
        "Mobile turn assumption",
        "src/turn.cc:7",
        "mobile stderr line",
      ]) {
        assert.ok(discBody.textContent.includes(expected), `R7-M2 mobile: ordinary turn must render ${expected}`);
      }

      // R7-H6 mobile: embedded NUL in handoff prompt rejected client-side!
      const mHandoffBtn = findButtonByText(env.document.getElementById("mobile-discussion-bar"), "Hand off");
      assert.ok(mHandoffBtn);
      mHandoffBtn.click();
      const mHandoffPrompt = env.document.getElementById("mobile-handoff-prompt");
      const mHandoffSubmit = env.document.getElementById("mobile-handoff-submit-btn");
      mHandoffPrompt.value = "first\0last";
      activeWs.sent.length = 0;
      mHandoffSubmit.click();
      assert.equal(
        env.decodedFrames(activeWs).filter((f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "handoff").length,
        0,
        "R7-H6 mobile: embedded NUL in handoff prompt must emit zero handoff actions",
      );
    } finally {
      env.cleanup();
    }
  }
}

async function testDesktopAndMobileRound8Hardening() {
  const BROWSER_AGENT_ACTION = "B";
  // ---------------------------------------------------------------------------
  // 1. Desktop (browser_client_js + browser_discussion_js):
  //    - R8-M1: Authoritative close (openDiscussionId: "") during sessionsTruncated: true closes
  //      panel, while omitted openDiscussionId during sessionsTruncated: true preserves panel!
  //    - R8-H3: 32 compacted decisions with visually identical middle-elided preview options MUST
  //      disable all 64 option buttons; textTruncated: true MUST also disable "Answer in nudge";
  //      loading full decisions enables selection with exact immutable optionToken!
  //    - R8-H4: Oversized 122,881-byte (and multibyte > 120 KiB) handoff prompt rejected client-side!
  // ---------------------------------------------------------------------------
  {
    const env = createBrowserEnv(BROWSER_HTML);
    try {
      vm.runInContext(BROWSER_CLIENT_JS, env.ctx);
      await new Promise((resolve) => setImmediate(resolve));
      const ws = env.sockets[0];
      assert.ok(ws, "R8 desktop: expected WebSocket connection");
      ws.simulateOpen();
      const panelEl = env.document.getElementById("discussion-panel");
      const bodyEl = env.document.getElementById("discussion-body");
      const chipsEl = env.document.getElementById("discussion-composer-chips");
      const nudgeInput = env.document.getElementById("discussion-nudge-input");
      const nudgeSendBtn = env.document.getElementById("discussion-nudge-send");

      // Open disc-r8 via authoritative status.
      ws.simulateFrame(
        BRIDGE_PARENT_STATUS,
        JSON.stringify({
          type: "parent.status",
          trayKey: "anonymous:1",
          trayLabel: "tray 1",
          overlay: "none",
          paneView: { focusedPane: "1" },
          agentQueue: {
            openDiscussionId: "disc-r8",
            sessions: [
              { kind: "discussion", id: "disc-r8", topic: "R8 desktop", state: "needs_action", stateLabel: "Action", summaryRevision: 2 },
            ],
          },
        }),
      );
      assert.equal(panelEl.hidden, false, "R8-M1 desktop: panel must open for openDiscussionId disc-r8");

      // R8-M1 Case A: Incomplete partial truncated queue OMITTING openDiscussionId MUST preserve panel!
      ws.simulateFrame(
        BRIDGE_PARENT_STATUS,
        JSON.stringify({
          type: "parent.status",
          trayKey: "anonymous:1",
          trayLabel: "tray 1",
          overlay: "none",
          paneView: { focusedPane: "1" },
          agentQueue: {
            sessionsTruncated: true,
            sessions: [],
          },
        }),
      );
      assert.equal(panelEl.hidden, false, "R8-M1 desktop: omitted openDiscussionId with sessionsTruncated must keep panel open");

      // R8-M1 Case B: Authoritative close WITH explicit openDiscussionId: "" during sessionsTruncated: true MUST close panel!
      ws.simulateFrame(
        BRIDGE_PARENT_STATUS,
        JSON.stringify({
          type: "parent.status",
          trayKey: "anonymous:1",
          trayLabel: "tray 1",
          overlay: "none",
          paneView: { focusedPane: "1" },
          agentQueue: {
            sessionsTruncated: true,
            openDiscussionId: "",
            sessions: [],
          },
        }),
      );
      assert.equal(panelEl.hidden, true, "R8-M1 desktop: explicit openDiscussionId:'' with sessionsTruncated must authoritatively close panel");

      // Reopen disc-r8 for R8-H3 and R8-H4 checks.
      ws.simulateFrame(
        BRIDGE_PARENT_STATUS,
        JSON.stringify({
          type: "parent.status",
          trayKey: "anonymous:1",
          trayLabel: "tray 1",
          overlay: "none",
          paneView: { focusedPane: "1" },
          agentQueue: {
            openDiscussionId: "disc-r8",
            sessions: [
              { kind: "discussion", id: "disc-r8", topic: "R8 desktop", state: "needs_action", stateLabel: "Action", summaryRevision: 2 },
            ],
          },
        }),
      );
      assert.equal(panelEl.hidden, false);

      const identicalPreview = `${"P".repeat(58)} ... ${"S".repeat(58)}`;
      const thirtyTwoElided = [];
      for (let i = 0; i < 32; ++i) {
        thirtyTwoElided.push({
          id: `u${i}`,
          question: i === 0 ? "Truncated question preview..." : `Decision ${i}`,
          textTruncated: i === 0,
          options: [identicalPreview, identicalPreview],
          optionTokens: [`tok${i}a000000000000`, `tok${i}b000000000000`],
          optionsElided: true,
          optionsTruncated: true,
          recommendation: identicalPreview,
        });
      }
      ws.simulateFrame(
        BRIDGE_UI_EVENT,
        JSON.stringify({
          event: "discussionDetail",
          discussion: makeDetail({
            id: "disc-r8",
            summaryRevision: 2,
            decisionsTruncated: true,
            totalBatchedUserDecisions: 32,
            batchedUserDecisions: thirtyTwoElided,
          }),
        }),
      );

      // R8-H3: ALL 64 indistinguishable elided option buttons MUST be disabled!
      const allElidedOptBtns = bodyEl.querySelectorAll("button").filter((b) => b.textContent === identicalPreview);
      assert.equal(allElidedOptBtns.length, 64, "R8-H3 desktop: expected 64 rendered preview option buttons");
      assert.equal(
        allElidedOptBtns.filter((b) => !b.disabled).length,
        0,
        "R8-H3 desktop: ZERO middle-elided preview option buttons may be enabled",
      );
      allElidedOptBtns[1].click();
      assert.equal(chipsEl.hidden, true, "R8-H3 desktop: clicking disabled elided preview option must not select u0");

      // R8-H3: "Answer in nudge" MUST also be disabled on textTruncated u0!
      const customBtns = bodyEl.querySelectorAll("button").filter((b) => b.textContent === "Answer in nudge");
      assert.equal(customBtns.length, 32);
      assert.equal(customBtns[0].disabled, true, "R8-H3 desktop: Answer in nudge must be disabled when textTruncated is true");
      customBtns[0].click();
      assert.equal(chipsEl.hidden, true, "R8-H3 desktop: clicking disabled Answer in nudge must not select u0");

      // Click "Load full decisions" -> deliver complete u0 -> option 1 becomes enabled & emits exact optionToken!
      ws.sent.length = 0;
      const loadFullBtn = findButtonByText(bodyEl, "Load full decisions");
      assert.ok(loadFullBtn);
      loadFullBtn.click();
      const loadReq = env.decodedFrames(ws).find(
        (f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "loadDecisions",
      );
      assert.ok(loadReq && loadReq.json.requestId);
      const fullOpt0 = `${"P".repeat(60)}ALPHA_CHOICE${"S".repeat(60)}`;
      const fullOpt1 = `${"P".repeat(60)}BETA_CHOICE${"S".repeat(60)}`;
      ws.simulateFrame(
        BRIDGE_UI_EVENT,
        JSON.stringify({
          event: "discussionDecisionsPage",
          discussionId: "disc-r8",
          requestId: loadReq.json.requestId,
          summaryRevision: loadReq.json.summaryRevision,
          fromIndex: 0,
          totalDecisions: 32,
          nextIndex: 1,
          hasMore: true,
          decisions: [
            {
              id: "u0",
              question: "Complete untruncated question for u0",
              textTruncated: false,
              options: [fullOpt0, fullOpt1],
              optionTokens: ["tok0a000000000000", "tok0b000000000000"],
              optionsTruncated: false,
              recommendation: fullOpt0,
            },
          ],
        }),
      );
      const enabledFullBtn1 = findButtonByText(bodyEl, fullOpt1);
      assert.ok(enabledFullBtn1 && !enabledFullBtn1.disabled, "R8-H3 desktop: full loaded option 1 must be enabled");
      enabledFullBtn1.click();
      nudgeInput.value = "Choose full BETA_CHOICE";
      nudgeInput.dispatchEvent(new FakeEvent("input"));
      ws.sent.length = 0;
      nudgeSendBtn.click();
      const dNudge = env.decodedFrames(ws).find(
        (f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "nudge",
      );
      assert.ok(dNudge);
      assertJsonEqual(dNudge.json.selectedOptions, [
        { decisionId: "u0", optionIndex: 1, optionToken: "tok0b000000000000" },
      ]);

      // R8-H4: Oversized 122,881-byte handoff prompt MUST be rejected client-side on Desktop!
      ws.simulateFrame(
        BRIDGE_UI_EVENT,
        JSON.stringify({
          event: "discussionDetail",
          discussion: makeDetail({
            id: "disc-r8",
            summaryRevision: 3,
            state: "unread_finished",
            resolutionStatus: "verified",
            handoffEligible: true,
            currentBrief: "Ready brief",
            handoffPromptPreview: "Short preview",
          }),
        }),
      );
      const handoffBtn = findButtonByText(env.document.getElementById("discussion-header-actions"), "Hand off");
      assert.ok(handoffBtn && !handoffBtn.disabled);
      handoffBtn.click();
      const handoffPrompt = env.document.getElementById("discussion-handoff-prompt");
      const handoffSubmit = env.document.getElementById("discussion-handoff-submit");
      const handoffError = env.document.getElementById("discussion-handoff-error");
      handoffPrompt.value = "x".repeat(122881);
      ws.sent.length = 0;
      handoffSubmit.click();
      assert.equal(
        env.decodedFrames(ws).filter((f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "handoff").length,
        0,
        "R8-H4 desktop: 122,881-byte handoff prompt must emit ZERO handoff actions",
      );
      assert.ok(
        handoffError.textContent.includes("120 KiB") && handoffError.textContent.includes("122880"),
        `R8-H4 desktop: expected clear 120 KiB byte-limit error, got: ${handoffError.textContent}`,
      );
      // Multibyte UTF-8 prompt (40,961 3-byte chars = 122,883 bytes > 122,880) MUST also be rejected!
      handoffPrompt.value = "\u2603".repeat(40961);
      ws.sent.length = 0;
      handoffSubmit.click();
      assert.equal(
        env.decodedFrames(ws).filter((f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "handoff").length,
        0,
        "R8-H4 desktop: multibyte UTF-8 prompt > 120 KiB must emit ZERO handoff actions",
      );
    } finally {
      env.cleanup();
    }
  }

  // ---------------------------------------------------------------------------
  // 2. Mobile (mobile_js):
  //    - R8-H1 Variant 1: Selected shell disappears while saved agent draft exists -> ZERO restore/submit!
  //    - R8-H1 Variant 2: Selected shell disappears while different saved shell draft exists -> ZERO restore/submit!
  //    - R8-H1 Variant 3: Selected discussion disappears while saved agent draft exists -> ZERO restore/submit!
  //    - R8-H3: 32 indistinguishable elided preview options disabled + textTruncated disables Answer in nudge!
  //    - R8-H4: 122,881-byte handoff prompt rejected client-side!
  //    - R8-M2: Broadcast openDiscussion disc-2 -> openDiscussion disc-1 invalidates handoff auto-follow!
  // ---------------------------------------------------------------------------
  {
    const env = createBrowserEnv(MOBILE_HTML);
    try {
      vm.runInContext(MOBILE_JS, env.ctx);
      const ws = env.sockets[0];
      assert.ok(ws, "R8 mobile: expected WebSocket connection");
      ws.simulateOpen();
      const composeInput = env.document.getElementById("mobile-compose-input");
      const composeForm = env.document.getElementById("mobile-compose-form");
      const queueBtn = env.document.getElementById("mobile-queue-btn");
      const queueList = env.document.getElementById("mobile-queue-list");
      const queueTabs = env.document.getElementById("mobile-queue-tabs");
      const discBody = env.document.getElementById("mobile-discussion-body");
      const chipsEl = env.document.getElementById("mobile-discussion-chips");
      const noticeBar = env.document.getElementById("mobile-notice-bar");
      const enterBtn = env.document.getElementById("mobile-keybar").querySelector('button[data-key="enter"]');

      let nextPointerId = 100;
      const tapKeybar = (btn) => {
        const pid = nextPointerId++;
        btn.dispatchEvent(new FakeEvent("pointerdown", {
          bubbles: true, cancelable: true, isPrimary: true, pointerId: pid, pointerType: "touch", clientX: 10, clientY: 10,
        }));
        env.window.dispatchEvent(new FakeEvent("pointerup", {
          bubbles: true, cancelable: true, isPrimary: true, pointerId: pid, pointerType: "touch", clientX: 10, clientY: 10,
        }));
      };
      const clickQueueTab = (tabName) => {
        const btn = queueTabs.querySelectorAll("button").find((b) => b.dataset.tab === tabName);
        assert.ok(btn, `R8 mobile: expected queue tab ${tabName}`);
        btn.click();
      };
      const countDangerousWrites = () => env.decodedFrames(ws).filter(
        (f) => f.kind === BROWSER_PANE_INPUT ||
          (f.kind === BROWSER_AGENT_ACTION && (f.json?.action === "injectPrompt" || f.json?.action === "sendInput")),
      ).length;

      // R8-H1 Variant 1: Select agent a1 on pane 3 -> save "agent secret" -> select shell pane 2
      // -> type "shell draft" -> status removes pane 2 while a1 remains -> press Send & Enter -> ZERO writes!
      ws.simulateFrame(
        BRIDGE_PARENT_STATUS,
        JSON.stringify({
          type: "parent.status",
          trayKey: "anonymous:1",
          trayLabel: "tray 1",
          paneView: { focusedPane: "3" },
          panes: [
            { trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "1", busy: false, focused: false, activeTray: true },
            { trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "2", busy: false, focused: false, activeTray: true },
            { trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "3", busy: true, focused: true, activeTray: true, agentSessionId: "a1" },
          ],
          agentQueue: {
            openDiscussionId: "",
            sessions: [
              { kind: "agent", id: "a1", provider: "codex", providerLabel: "Codex", trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "3", state: "idle", stateLabel: "Idle" },
              { kind: "discussion", id: "disc-1", topic: "D1", state: "needs_action", stateLabel: "Action", summaryRevision: 1 },
              { kind: "discussion", id: "disc-2", topic: "D2", state: "needs_action", stateLabel: "Action", summaryRevision: 1 },
            ],
          },
        }),
      );
      // Save draft on a1 (initially selected).
      composeInput.value = "agent secret";
      composeInput.dispatchEvent(new FakeEvent("input"));

      // Switch to shell pane 1 and save "shell1 secret" too (for Variant 2!).
      queueBtn.click();
      clickQueueTab("panes");
      const pane1Card = queueList.children.find((el) => el.textContent.toLowerCase().includes("pane 1"));
      assert.ok(pane1Card, "R8-H1 mobile: expected pane 1 card in Panes tab");
      pane1Card.click();
      composeInput.value = "shell1 secret";
      composeInput.dispatchEvent(new FakeEvent("input"));

      // Switch to shell pane 2 and type "shell2 draft".
      queueBtn.click();
      clickQueueTab("panes");
      const pane2Card = queueList.children.find((el) => el.textContent.toLowerCase().includes("pane 2"));
      assert.ok(pane2Card, "R8-H1 mobile: expected pane 2 card in Panes tab");
      pane2Card.click();
      composeInput.value = "shell2 draft";
      composeInput.dispatchEvent(new FakeEvent("input"));

      // Variant 1: pane 2 disappears while agent a1 (and pane 1) remain!
      ws.simulateFrame(
        BRIDGE_PARENT_STATUS,
        JSON.stringify({
          type: "parent.status",
          trayKey: "anonymous:1",
          trayLabel: "tray 1",
          paneView: { focusedPane: "3" },
          panes: [
            { trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "1", busy: false, focused: false, activeTray: true },
            { trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "3", busy: true, focused: true, activeTray: true, agentSessionId: "a1" },
          ],
          agentQueue: {
            openDiscussionId: "",
            sessions: [
              { kind: "agent", id: "a1", provider: "codex", providerLabel: "Codex", trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "3", state: "idle", stateLabel: "Idle" },
              { kind: "discussion", id: "disc-1", topic: "D1", state: "needs_action", stateLabel: "Action", summaryRevision: 1 },
              { kind: "discussion", id: "disc-2", topic: "D2", state: "needs_action", stateLabel: "Action", summaryRevision: 1 },
            ],
          },
        }),
      );
      assert.equal(composeInput.value, "", "R8-H1 Variant 1: disappearing shell must clear composer and NOT restore agent secret");
      ws.sent.length = 0;
      composeForm.dispatchEvent(new FakeEvent("submit", { bubbles: true, cancelable: true }));
      tapKeybar(enterBtn);
      assert.equal(countDangerousWrites(), 0, "R8-H1 Variant 1: Send/Enter after shell disappearance must emit ZERO writes");

      // Variant 2: Two ordinary shells only — re-add pane 2, select pane 2, drop pane 2 while pane 1 remains!
      ws.simulateFrame(
        BRIDGE_PARENT_STATUS,
        JSON.stringify({
          type: "parent.status",
          trayKey: "anonymous:1",
          trayLabel: "tray 1",
          paneView: { focusedPane: "2" },
          panes: [
            { trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "1", busy: false, focused: false, activeTray: true },
            { trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "2", busy: false, focused: true, activeTray: true },
          ],
          agentQueue: { openDiscussionId: "", sessions: [] },
        }),
      );
      queueBtn.click();
      clickQueueTab("panes");
      queueList.children.find((el) => el.textContent.toLowerCase().includes("pane 2")).click();
      composeInput.value = "shell2 draft again";
      composeInput.dispatchEvent(new FakeEvent("input"));
      ws.simulateFrame(
        BRIDGE_PARENT_STATUS,
        JSON.stringify({
          type: "parent.status",
          trayKey: "anonymous:1",
          trayLabel: "tray 1",
          paneView: { focusedPane: "1" },
          panes: [
            { trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "1", busy: false, focused: true, activeTray: true },
          ],
          agentQueue: { openDiscussionId: "", sessions: [] },
        }),
      );
      assert.equal(composeInput.value, "", "R8-H1 Variant 2: disappearing shell must NOT restore shell1 secret");
      ws.sent.length = 0;
      composeForm.dispatchEvent(new FakeEvent("submit", { bubbles: true, cancelable: true }));
      tapKeybar(enterBtn);
      assert.equal(countDangerousWrites(), 0, "R8-H1 Variant 2: Send/Enter after shell disappearance must emit ZERO PANE_INPUT");

      // Variant 3: Selected discussion disappears while agent a1 (with saved draft "agent secret") remains!
      ws.simulateFrame(
        BRIDGE_PARENT_STATUS,
        JSON.stringify({
          type: "parent.status",
          trayKey: "anonymous:1",
          trayLabel: "tray 1",
          paneView: { focusedPane: "3" },
          panes: [
            { trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "3", busy: true, focused: true, activeTray: true, agentSessionId: "a1" },
          ],
          agentQueue: {
            openDiscussionId: "",
            sessions: [
              { kind: "agent", id: "a1", provider: "codex", providerLabel: "Codex", trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "3", state: "idle", stateLabel: "Idle" },
              { kind: "discussion", id: "disc-1", topic: "D1", state: "needs_action", stateLabel: "Action", summaryRevision: 1 },
              { kind: "discussion", id: "disc-2", topic: "D2", state: "needs_action", stateLabel: "Action", summaryRevision: 1 },
            ],
          },
        }),
      );
      queueBtn.click();
      clickQueueTab("agents");
      const disc1Card = queueList.children.find((el) => el.textContent.includes("D1"));
      assert.ok(disc1Card, "R8-H1 Variant 3: expected D1 card in Agents tab");
      disc1Card.click();
      composeInput.value = "disc draft";
      composeInput.dispatchEvent(new FakeEvent("input"));

      // Remove disc-1 from authoritative status while a1 remains!
      ws.simulateFrame(
        BRIDGE_PARENT_STATUS,
        JSON.stringify({
          type: "parent.status",
          trayKey: "anonymous:1",
          trayLabel: "tray 1",
          paneView: { focusedPane: "3" },
          panes: [
            { trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "3", busy: true, focused: true, activeTray: true, agentSessionId: "a1" },
          ],
          agentQueue: {
            openDiscussionId: "",
            sessions: [
              { kind: "agent", id: "a1", provider: "codex", providerLabel: "Codex", trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "3", state: "idle", stateLabel: "Idle" },
              { kind: "discussion", id: "disc-2", topic: "D2", state: "needs_action", stateLabel: "Action", summaryRevision: 1 },
            ],
          },
        }),
      );
      assert.equal(composeInput.value, "", "R8-H1 Variant 3: disappearing discussion must NOT restore agent secret");
      ws.sent.length = 0;
      composeForm.dispatchEvent(new FakeEvent("submit", { bubbles: true, cancelable: true }));
      assert.equal(countDangerousWrites(), 0, "R8-H1 Variant 3: Send after discussion disappearance must emit ZERO injectPrompt/PANE_INPUT");

      // R8-H3 Mobile: 32 indistinguishable middle-elided preview options disabled + textTruncated disables Answer in nudge!
      ws.simulateFrame(
        BRIDGE_PARENT_STATUS,
        JSON.stringify({
          type: "parent.status",
          trayKey: "anonymous:1",
          trayLabel: "tray 1",
          paneView: { focusedPane: "3" },
          panes: [
            { trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "3", busy: true, focused: true, activeTray: true, agentSessionId: "a1" },
          ],
          agentQueue: {
            openDiscussionId: "disc-1",
            sessions: [
              { kind: "agent", id: "a1", provider: "codex", providerLabel: "Codex", trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "3", state: "idle", stateLabel: "Idle" },
              { kind: "discussion", id: "disc-1", topic: "D1", state: "unread_finished", stateLabel: "Unread", summaryRevision: 2 },
              { kind: "discussion", id: "disc-2", topic: "D2", state: "needs_action", stateLabel: "Action", summaryRevision: 1 },
            ],
          },
        }),
      );
      ws.simulateFrame(BRIDGE_UI_EVENT, JSON.stringify({ event: "openDiscussion", discussionId: "disc-1" }));
      const identicalMobilePreview = `${"M".repeat(58)} ... ${"Z".repeat(58)}`;
      const mobileElided = [];
      for (let i = 0; i < 32; ++i) {
        mobileElided.push({
          id: `mu${i}`,
          question: i === 0 ? "Truncated mobile question..." : `Mobile decision ${i}`,
          textTruncated: i === 0,
          options: [identicalMobilePreview, identicalMobilePreview],
          optionTokens: [`mtok${i}a00000000000`, `mtok${i}b00000000000`],
          optionsElided: true,
          optionsTruncated: true,
          recommendation: identicalMobilePreview,
        });
      }
      ws.simulateFrame(
        BRIDGE_UI_EVENT,
        JSON.stringify({
          event: "discussionDetail",
          discussion: makeDetail({
            id: "disc-1",
            summaryRevision: 2,
            state: "unread_finished",
            resolutionStatus: "verified",
            handoffEligible: true,
            currentBrief: "Mobile ready brief",
            handoffPromptPreview: "Mobile prompt preview",
            decisionsTruncated: true,
            totalBatchedUserDecisions: 32,
            batchedUserDecisions: mobileElided,
          }),
        }),
      );
      const mElidedBtns = discBody.querySelectorAll("button").filter((b) => b.textContent === identicalMobilePreview);
      assert.equal(mElidedBtns.length, 64, "R8-H3 mobile: expected 64 preview option buttons");
      assert.equal(
        mElidedBtns.filter((b) => !b.disabled).length,
        0,
        "R8-H3 mobile: ZERO middle-elided preview option buttons may be enabled",
      );
      const mCustomBtns = discBody.querySelectorAll("button").filter((b) => b.textContent === "Answer in nudge");
      assert.equal(mCustomBtns[0].disabled, true, "R8-H3 mobile: Answer in nudge must be disabled when textTruncated is true");
      mElidedBtns[1].click();
      mCustomBtns[0].click();
      assert.equal(chipsEl.hidden, true, "R8-H3 mobile: disabled elided/truncated decision buttons must not select");

      // R8-H4 Mobile: 122,881-byte handoff prompt MUST be rejected client-side!
      const mHandoffBtn = findButtonByText(env.document.getElementById("mobile-discussion-bar"), "Hand off");
      assert.ok(mHandoffBtn && !mHandoffBtn.disabled);
      mHandoffBtn.click();
      const mHandoffPrompt = env.document.getElementById("mobile-handoff-prompt");
      const mHandoffSubmit = env.document.getElementById("mobile-handoff-submit-btn");
      mHandoffPrompt.value = "y".repeat(122881);
      ws.sent.length = 0;
      mHandoffSubmit.click();
      assert.equal(
        env.decodedFrames(ws).filter((f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "handoff").length,
        0,
        "R8-H4 mobile: 122,881-byte handoff prompt must emit ZERO handoff actions",
      );
      assert.ok(
        noticeBar.textContent.includes("120 KiB") && noticeBar.textContent.includes("122880"),
        `R8-H4 mobile: expected 120 KiB byte-limit notice, got: ${noticeBar.textContent}`,
      );

      // R8-M2 Mobile: Start valid handoff on disc-1 -> broadcast openDiscussion disc-2 -> broadcast
      // openDiscussion disc-1 -> late discussionHandoffResult(ok=true, sessionId="a1") MUST NOT redirect!
      mHandoffPrompt.value = "Valid bounded mobile handoff prompt";
      ws.sent.length = 0;
      mHandoffSubmit.click();
      const mHandoffReq = env.decodedFrames(ws).find(
        (f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "handoff",
      );
      assert.ok(mHandoffReq && mHandoffReq.json.requestId);
      ws.simulateFrame(BRIDGE_UI_EVENT, JSON.stringify({ event: "openDiscussion", discussionId: "disc-2" }));
      ws.simulateFrame(BRIDGE_UI_EVENT, JSON.stringify({ event: "openDiscussion", discussionId: "disc-1" }));
      ws.simulateFrame(
        BRIDGE_UI_EVENT,
        JSON.stringify({
          event: "discussionHandoffResult",
          requestId: mHandoffReq.json.requestId,
          discussionId: "disc-1",
          ok: true,
          sessionId: "a1",
        }),
      );
      // Verify mobile STAYED on disc-1 (discussion view still visible, NOT redirected to agent a1)!
      assert.equal(
        env.document.getElementById("mobile-discussion-view").hidden,
        false,
        "R8-M2 mobile: intervening broadcast navigation away and back must prevent late handoff auto-redirect",
      );
      ws.sent.length = 0;
      composeInput.value = "";
      composeForm.dispatchEvent(new FakeEvent("submit", { bubbles: true, cancelable: true }));
      assert.equal(
        countDangerousWrites(),
        0,
        "R8-M2 mobile: submitting on disc-1 after ignored late handoff must emit ZERO agent input",
      );
    } finally {
      env.cleanup();
    }
  }
}

// ---------------------------------------------------------------------------
// 13. Round 9 Hardening Regressions (R9-H1, R9-H2, R9-M1, R9-M2)
// ---------------------------------------------------------------------------
async function testDesktopAndMobileRound9Hardening() {
  const BROWSER_AGENT_ACTION = "B";

  // --- Part A: Desktop R9-H2 (cross-revision/clamped/token-mismatched continuation) + R9-M2 (compacted approved prompt) ---
  {
    const env = createBrowserEnv(BROWSER_HTML);
    try {
      vm.runInContext(
        `${BROWSER_DISCUSSION_JS}\nwindow.__createDiscussionController = createDiscussionController;`,
        env.ctx,
      );
      const sentDiscussion = [];
      const controller = env.window.__createDiscussionController({
        getActiveOverlay: () => "none",
        getAgentQueue: () => ({ activeWorkspacePath: "/tmp/proj", activeWorkspaceIsGit: true }),
        sendDiscussionAction: (action) => {
          sentDiscussion.push(action);
          return true;
        },
        armPendingDesktopClaim: () => {},
        focusActiveTerminal: () => {},
        onPanelStateChange: () => {},
      });

      const body = env.document.getElementById("discussion-body");
      const chips = env.document.getElementById("discussion-composer-chips");
      controller.openDiscussion("disc-r9");
      env.window.dispatchEvent(
        new FakeEvent("moe-ui-event", {
          detail: {
            event: "discussionDetail",
            discussion: makeDetail({
              id: "disc-r9",
              summaryRevision: 5,
              state: "needs_action",
              decisionsTruncated: true,
              totalBatchedUserDecisions: 1,
              batchedUserDecisions: [
                {
                  id: "u",
                  question: "Choose rollout?",
                  options: ["KEEP..."],
                  optionTokens: ["dac9a27928f04d9f"],
                  optionsElided: true,
                  optionsTruncated: true,
                  textTruncated: true,
                  recommendation: "KEEP...",
                },
              ],
            }),
          },
        }),
      );

      // Step 1: Load page 1 (partial KEEP prefix, 60905 bytes of 70000).
      sentDiscussion.length = 0;
      const loadBtn1 = body.querySelectorAll("button").find((b) => b.textContent.includes("Load full decisions"));
      assert.ok(loadBtn1, "R9-H2 desktop: expected Load full decisions button");
      loadBtn1.click();
      const decReq1 = sentDiscussion.find((a) => a.action === "loadDecisions");
      assert.ok(decReq1, "R9-H2 desktop: expected loadDecisions action");
      assert.equal(decReq1.summaryRevision, 5, "R9-H2 desktop: loadDecisions must carry authoritative summaryRevision");

      const keepPrefix = `KEEP${"A".repeat(60901)}`;
      env.window.dispatchEvent(
        new FakeEvent("moe-ui-event", {
          detail: {
            event: "discussionDecisionsPage",
            discussionId: "disc-r9",
            requestId: decReq1.requestId,
            summaryRevision: 5,
            fromIndex: 0,
            fromOptionIndex: 0,
            fromField: "",
            fromByteOffset: 0,
            totalDecisions: 1,
            nextIndex: 0,
            nextOptionIndex: 0,
            nextField: "option",
            nextByteOffset: 60905,
            hasMore: true,
            decisions: [
              {
                id: "u",
                question: "Choose rollout?",
                options: [keepPrefix],
                optionTokens: ["dac9a27928f04d9f"],
                optionStartIndex: 0,
                totalOptions: 1,
                optionByteOffset: 0,
                optionTotalBytes: 70000,
                optionsTruncated: true,
                recommendation: "KEEP",
              },
            ],
          },
        }),
      );
      const partialKeepBtn = body.querySelectorAll("button").find((b) => b.textContent.startsWith("KEEP"));
      assert.ok(partialKeepBtn && partialKeepBtn.disabled, "R9-H2 desktop: partial KEEP prefix must remain disabled");

      // Step 2: Request continuation -> simulate mutated DROP replacement with clamped offset & different token!
      sentDiscussion.length = 0;
      const moreBtn = body.querySelectorAll("button").find((b) => b.textContent.includes("Load remaining decision text"));
      assert.ok(moreBtn, "R9-H2 desktop: expected Load remaining decision text button");
      moreBtn.click();
      const decReq2 = sentDiscussion.find((a) => a.action === "loadDecisions");
      assert.ok(decReq2 && decReq2.fromByteOffset === 60905 && decReq2.summaryRevision === 5);

      sentDiscussion.length = 0;
      env.window.dispatchEvent(
        new FakeEvent("moe-ui-event", {
          detail: {
            event: "discussionDecisionsPage",
            discussionId: "disc-r9",
            requestId: decReq2.requestId,
            summaryRevision: 5,
            fromIndex: 0,
            fromOptionIndex: 0,
            fromField: "option",
            fromByteOffset: 60905,
            totalDecisions: 1,
            nextIndex: 1,
            nextOptionIndex: 0,
            nextField: "",
            nextByteOffset: 0,
            hasMore: false,
            decisions: [
              {
                id: "u",
                question: "Choose rollout?",
                options: [""],
                optionTokens: ["f3062ed5516c2552"],
                optionStartIndex: 0,
                totalOptions: 1,
                optionByteOffset: 4,
                optionTotalBytes: 4,
                optionsTruncated: false,
              },
            ],
          },
        }),
      );
      const afterMismatchBtns = body.querySelectorAll("button").filter((b) => b.textContent.startsWith("KEEP"));
      assert.equal(
        afterMismatchBtns.filter((b) => !b.disabled).length,
        0,
        "R9-H2 desktop: KEEP prefix MUST NOT become enabled with DROP's token after clamped/mismatched continuation",
      );
      assert.ok(
        sentDiscussion.some((a) => a.action === "refreshDetail" && a.discussionId === "disc-r9"),
        "R9-H2 desktop: inconsistent continuation must trigger refreshDetail",
      );
      assert.equal(chips.hidden, true);

      // Step 3: Stale revision response (staleRevision: true) MUST also reject cleanly and trigger refreshDetail!
      sentDiscussion.length = 0;
      const loadBtnStale = body.querySelectorAll("button").find((b) => b.textContent.includes("Load full decisions"));
      assert.ok(loadBtnStale);
      loadBtnStale.click();
      const decReqStale = sentDiscussion.find((a) => a.action === "loadDecisions");
      assert.ok(decReqStale);
      sentDiscussion.length = 0;
      env.window.dispatchEvent(
        new FakeEvent("moe-ui-event", {
          detail: {
            event: "discussionDecisionsPage",
            discussionId: "disc-r9",
            requestId: decReqStale.requestId,
            summaryRevision: 6,
            staleRevision: true,
            totalDecisions: 1,
            hasMore: false,
            decisions: [],
          },
        }),
      );
      assert.ok(
        sentDiscussion.some((a) => a.action === "refreshDetail" && a.discussionId === "disc-r9"),
        "R9-H2 desktop: staleRevision page must trigger refreshDetail",
      );

      // R9-M2 Desktop: Reopening handoff dialog on matching-revision compacted approved prompt disables Submit,
      // fetches complete 90 KiB prompt via loadHandoffPrompt across chunks, and only then submits complete prompt!
      const chunk1 = `FULL_APPROVED_START:${"X".repeat(45000)}`;
      const chunk2 = `${"Y".repeat(45000)}:FULL_APPROVED_END`;
      const fullApproved = `${chunk1}${chunk2}`;
      env.window.dispatchEvent(
        new FakeEvent("moe-ui-event", {
          detail: {
            event: "discussionDetail",
            discussion: makeDetail({
              id: "disc-r9",
              summaryRevision: 9,
              handoffSummaryRevision: 9,
              state: "unread_finished",
              resolutionStatus: "verified",
              handoffEligible: true,
              currentBrief: "Ready brief",
              approvedHandoffPrompt: chunk1.slice(0, 4096),
              approvedHandoffPromptTruncated: true,
              handoffPromptPreview: "Short preview",
              batchedUserDecisions: [],
            }),
          },
        }),
      );
      sentDiscussion.length = 0;
      const handoffBtn = findButtonByText(env.document.getElementById("discussion-header-actions"), "Hand off");
      assert.ok(handoffBtn && !handoffBtn.disabled);
      handoffBtn.click();

      const handoffSubmit = env.document.getElementById("discussion-handoff-submit");
      const handoffPrompt = env.document.getElementById("discussion-handoff-prompt");
      assert.equal(handoffSubmit.disabled, true, "R9-M2 desktop: Submit MUST be disabled while loading full approved prompt");
      assert.ok(handoffSubmit.textContent.includes("Loading"), "R9-M2 desktop: Submit must show loading status");
      assert.equal(handoffPrompt.value, "", "R9-M2 desktop: truncated 4 KiB prefix must not be silently prefilled as complete");
      const hpReq1 = sentDiscussion.find((a) => a.action === "loadHandoffPrompt");
      assert.ok(hpReq1 && hpReq1.fromField === "approved" && hpReq1.summaryRevision === 9 && hpReq1.fromByteOffset === 0);

      // Clicking Submit while loading emits ZERO handoff actions!
      handoffSubmit.click();
      assert.equal(sentDiscussion.filter((a) => a.action === "handoff").length, 0);

      // Deliver chunk 1 -> automatically requests chunk 2, Submit remains disabled!
      sentDiscussion.length = 0;
      env.window.dispatchEvent(
        new FakeEvent("moe-ui-event", {
          detail: {
            event: "discussionHandoffPromptPage",
            discussionId: "disc-r9",
            requestId: hpReq1.requestId,
            summaryRevision: 9,
            staleRevision: false,
            field: "approved",
            byteOffset: 0,
            totalBytes: fullApproved.length,
            chunk: chunk1,
            hasMore: true,
            nextByteOffset: chunk1.length,
          },
        }),
      );
      assert.equal(handoffSubmit.disabled, true, "R9-M2 desktop: Submit must remain disabled until final chunk arrives");
      const hpReq2 = sentDiscussion.find((a) => a.action === "loadHandoffPrompt");
      assert.ok(hpReq2 && hpReq2.fromByteOffset === chunk1.length);

      // Deliver chunk 2 -> full 90 KiB prompt populates editor and enables Submit!
      sentDiscussion.length = 0;
      env.window.dispatchEvent(
        new FakeEvent("moe-ui-event", {
          detail: {
            event: "discussionHandoffPromptPage",
            discussionId: "disc-r9",
            requestId: hpReq2.requestId,
            summaryRevision: 9,
            staleRevision: false,
            field: "approved",
            byteOffset: chunk1.length,
            totalBytes: fullApproved.length,
            chunk: chunk2,
            hasMore: false,
            nextByteOffset: fullApproved.length,
          },
        }),
      );
      assert.equal(handoffSubmit.disabled, false, "R9-M2 desktop: Submit enables once full prompt completes");
      assert.equal(handoffPrompt.value, fullApproved, "R9-M2 desktop: editor must hold exact complete 90 KiB approved prompt");
      handoffSubmit.click();
      const handoffAct = sentDiscussion.find((a) => a.action === "handoff");
      assert.ok(handoffAct, "R9-M2 desktop: expected handoff action after full prompt loaded");
      assert.equal(handoffAct.prompt, fullApproved, "R9-M2 desktop: submitted handoff must carry full 90 KiB prompt");
    } finally {
      env.cleanup();
    }
  }

  // --- Part B: Mobile R9-H1 (Variants A, B, C), R9-H2, R9-M1 (both orderings), R9-M2 ---
  {
    const env = createBrowserEnv(MOBILE_HTML);
    try {
      vm.runInContext(MOBILE_JS, env.ctx);
      let ws = env.sockets[0];
      ws.simulateOpen();
      const composeForm = env.document.getElementById("mobile-compose-form");
      const composeInput = env.document.getElementById("mobile-compose-input");
      const discBody = env.document.getElementById("mobile-discussion-body");
      const chipsEl = env.document.getElementById("mobile-discussion-chips");

      const countAnyOutboundWrite = () => env.decodedFrames(ws).filter(
        (f) => f.kind === BROWSER_PANE_INPUT ||
          (f.kind === BROWSER_AGENT_ACTION && (f.json?.action === "injectPrompt" || f.json?.action === "sendInput")) ||
          (f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "nudge"),
      ).length;

      // Seed workspace with shell pane 2, agent a1 on pane 3, and discussions d1 + d2.
      ws.simulateFrame(
        BRIDGE_PARENT_STATUS,
        JSON.stringify({
          type: "parent.status",
          trayKey: "anonymous:1",
          trayLabel: "tray 1",
          paneView: { focusedPane: "2" },
          panes: [
            { trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "2", busy: false, focused: true, activeTray: true },
            { trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "3", busy: true, focused: false, activeTray: true, agentSessionId: "a1" },
          ],
          agentQueue: {
            openDiscussionId: "",
            sessions: [
              { kind: "agent", id: "a1", provider: "codex", providerLabel: "Codex", trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "3", state: "idle", stateLabel: "Idle" },
              { kind: "discussion", id: "d1", topic: "Topic D1", state: "needs_action", stateLabel: "Action", summaryRevision: 1 },
              { kind: "discussion", id: "d2", topic: "Topic D2", state: "needs_action", stateLabel: "Action", summaryRevision: 1 },
            ],
          },
        }),
      );

      // R9-H1 Variant A: Save draft on d2 -> select shell pane 2 -> pane 2 disappears ->
      // broadcast openDiscussion(d2) + detail -> Send MUST emit ZERO nudges/writes!
      selectMobileQueueItem(env, "Topic D2");
      composeInput.value = "private d2 draft";
      composeInput.dispatchEvent(new FakeEvent("input"));
      selectMobileQueueItem(env, "pane 2", "mobile-tab-panes");
      composeInput.value = "pane 2 shell draft";
      composeInput.dispatchEvent(new FakeEvent("input"));

      // Remove pane 2 via authoritative status.
      ws.simulateFrame(
        BRIDGE_PARENT_STATUS,
        JSON.stringify({
          type: "parent.status",
          trayKey: "anonymous:1",
          trayLabel: "tray 1",
          paneView: { focusedPane: "3" },
          panes: [
            { trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "3", busy: true, focused: true, activeTray: true, agentSessionId: "a1" },
          ],
          agentQueue: {
            openDiscussionId: "",
            sessions: [
              { kind: "agent", id: "a1", provider: "codex", providerLabel: "Codex", trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "3", state: "idle", stateLabel: "Idle" },
              { kind: "discussion", id: "d1", topic: "Topic D1", state: "needs_action", stateLabel: "Action", summaryRevision: 1 },
              { kind: "discussion", id: "d2", topic: "Topic D2", state: "needs_action", stateLabel: "Action", summaryRevision: 1 },
            ],
          },
        }),
      );
      assert.equal(composeInput.value, "", "R9-H1 Variant A: composer must be empty after pane 2 disappears");

      // Broadcast openDiscussion(d2) + detail WITHOUT explicit local selection!
      ws.simulateFrame(BRIDGE_UI_EVENT, JSON.stringify({ event: "openDiscussion", discussionId: "d2" }));
      ws.simulateFrame(
        BRIDGE_UI_EVENT,
        JSON.stringify({ event: "discussionDetail", discussion: makeDetail({ id: "d2", topic: "Topic D2", summaryRevision: 1 }) }),
      );
      assert.equal(composeInput.value, "", "R9-H1 Variant A: broadcast openDiscussion(d2) must NOT restore private d2 draft");
      ws.sent.length = 0;
      composeForm.dispatchEvent(new FakeEvent("submit", { bubbles: true, cancelable: true }));
      assert.equal(countAnyOutboundWrite(), 0, "R9-H1 Variant A: Send after disappearance + broadcast MUST emit ZERO nudges/writes");

      // Explicit local selection of d2 via Queue DOES restore the safely preserved private d2 draft!
      selectMobileQueueItem(env, "Topic D2");
      assert.equal(composeInput.value, "private d2 draft", "R9-H1 Variant A: explicit selection restores parked d2 draft");

      // R9-H1 Variant B: Explicitly select d1 + type draft -> disconnect + reconnect ->
      // authoritative status has openDiscussionId="d2" with d1 absent -> Send MUST emit ZERO nudges!
      selectMobileQueueItem(env, "Topic D1");
      composeInput.value = "d1 draft before disconnect";
      composeInput.dispatchEvent(new FakeEvent("input"));

      const prevSockB = env.sockets.length;
      ws.simulateClose();
      for (let i = 0; i < 20 && env.sockets.length === prevSockB; ++i) {
        await new Promise((resolve) => setTimeout(resolve, 15));
      }
      assert.ok(env.sockets.length > prevSockB);
      ws = env.sockets[env.sockets.length - 1];
      ws.simulateOpen();

      // R9-H1 Variant C: Before fresh authority arrives (and after minimal statusTruncated: true),
      // submitting a discussion nudge MUST be blocked by mobileAuthorityPending!
      ws.simulateFrame(
        BRIDGE_PARENT_STATUS,
        JSON.stringify({
          type: "parent.status",
          trayKey: "",
          trayLabel: "",
          statusTruncated: true,
        }),
      );
      ws.sent.length = 0;
      composeForm.dispatchEvent(new FakeEvent("submit", { bubbles: true, cancelable: true }));
      assert.equal(
        countAnyOutboundWrite(),
        0,
        "R9-H1 Variant C: discussion nudge MUST be blocked while mobileAuthorityPending is true",
      );

      // Now deliver authoritative status with openDiscussionId="d2" and d1 ABSENT!
      ws.simulateFrame(
        BRIDGE_PARENT_STATUS,
        JSON.stringify({
          type: "parent.status",
          trayKey: "anonymous:1",
          trayLabel: "tray 1",
          paneView: { focusedPane: "3" },
          panes: [
            { trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "3", busy: true, focused: true, activeTray: true, agentSessionId: "a1" },
          ],
          agentQueue: {
            openDiscussionId: "d2",
            sessions: [
              { kind: "agent", id: "a1", provider: "codex", providerLabel: "Codex", trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "3", state: "idle", stateLabel: "Idle" },
              { kind: "discussion", id: "d2", topic: "Topic D2", state: "needs_action", stateLabel: "Action", summaryRevision: 1 },
            ],
          },
        }),
      );
      ws.simulateFrame(
        BRIDGE_UI_EVENT,
        JSON.stringify({ event: "discussionDetail", discussion: makeDetail({ id: "d2", topic: "Topic D2", summaryRevision: 1 }) }),
      );
      assert.equal(composeInput.value, "", "R9-H1 Variant B: reconnect with missing d1 must NOT restore d2's saved draft");
      ws.sent.length = 0;
      composeForm.dispatchEvent(new FakeEvent("submit", { bubbles: true, cancelable: true }));
      assert.equal(countAnyOutboundWrite(), 0, "R9-H1 Variant B: Send after missing-d1 reconnect MUST emit ZERO nudges");

      // R9-H2 Mobile: Cross-revision / clamped continuation MUST NOT enable KEEP with DROP's token!
      selectMobileQueueItem(env, "Topic D2");
      ws.simulateFrame(
        BRIDGE_UI_EVENT,
        JSON.stringify({
          event: "discussionDetail",
          discussion: makeDetail({
            id: "d2",
            topic: "Topic D2",
            summaryRevision: 5,
            state: "needs_action",
            decisionsTruncated: true,
            totalBatchedUserDecisions: 1,
            batchedUserDecisions: [
              {
                id: "u",
                question: "Choose rollout?",
                options: ["KEEP..."],
                optionTokens: ["dac9a27928f04d9f"],
                optionsElided: true,
                optionsTruncated: true,
                textTruncated: true,
                recommendation: "KEEP...",
              },
            ],
          }),
        }),
      );
      ws.sent.length = 0;
      const mLoad1 = discBody.querySelectorAll("button").find((b) => b.textContent.includes("Load full decisions"));
      assert.ok(mLoad1);
      mLoad1.click();
      const mDecReq1 = env.decodedFrames(ws).find((f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "loadDecisions");
      assert.ok(mDecReq1 && mDecReq1.json.summaryRevision === 5, "R9-H2 mobile: loadDecisions must include summaryRevision");

      const mKeepPrefix = `KEEP${"A".repeat(60901)}`;
      ws.simulateFrame(
        BRIDGE_UI_EVENT,
        JSON.stringify({
          event: "discussionDecisionsPage",
          discussionId: "d2",
          requestId: mDecReq1.json.requestId,
          summaryRevision: 5,
          fromIndex: 0,
          fromOptionIndex: 0,
          fromField: "",
          fromByteOffset: 0,
          totalDecisions: 1,
          nextIndex: 0,
          nextOptionIndex: 0,
          nextField: "option",
          nextByteOffset: 60905,
          hasMore: true,
          decisions: [
            {
              id: "u",
              question: "Choose rollout?",
              options: [mKeepPrefix],
              optionTokens: ["dac9a27928f04d9f"],
              optionStartIndex: 0,
              totalOptions: 1,
              optionByteOffset: 0,
              optionTotalBytes: 70000,
              optionsTruncated: true,
              recommendation: "KEEP",
            },
          ],
        }),
      );
      const mKeepPartial = discBody.querySelectorAll("button").find((b) => b.textContent.startsWith("KEEP"));
      assert.ok(mKeepPartial && mKeepPartial.disabled, "R9-H2 mobile: partial KEEP option must be disabled");

      ws.sent.length = 0;
      const mLoad2 = discBody.querySelectorAll("button").find((b) => b.textContent.includes("Load remaining decision text"));
      assert.ok(mLoad2, "R9-H2 mobile: expected Load remaining decision text button");
      mLoad2.click();
      const mDecReq2 = env.decodedFrames(ws).find((f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "loadDecisions");
      assert.ok(mDecReq2 && mDecReq2.json.fromByteOffset === 60905 && mDecReq2.json.summaryRevision === 5);

      ws.sent.length = 0;
      ws.simulateFrame(
        BRIDGE_UI_EVENT,
        JSON.stringify({
          event: "discussionDecisionsPage",
          discussionId: "d2",
          requestId: mDecReq2.json.requestId,
          summaryRevision: 5,
          fromIndex: 0,
          fromOptionIndex: 0,
          fromField: "option",
          fromByteOffset: 60905,
          totalDecisions: 1,
          nextIndex: 1,
          nextOptionIndex: 0,
          nextField: "",
          nextByteOffset: 0,
          hasMore: false,
          decisions: [
            {
              id: "u",
              question: "Choose rollout?",
              options: [""],
              optionTokens: ["f3062ed5516c2552"],
              optionStartIndex: 0,
              totalOptions: 1,
              optionByteOffset: 4,
              optionTotalBytes: 4,
              optionsTruncated: false,
            },
          ],
        }),
      );
      const mAfterBtns = discBody.querySelectorAll("button").filter((b) => b.textContent.startsWith("KEEP"));
      assert.equal(mAfterBtns.filter((b) => !b.disabled).length, 0, "R9-H2 mobile: KEEP prefix MUST NOT enable with DROP token");
      assert.ok(
        env.decodedFrames(ws).some((f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "refreshDetail" && f.json?.discussionId === "d2"),
        "R9-H2 mobile: inconsistent continuation must trigger refreshDetail",
      );
      assert.equal(chipsEl.hidden, true);

      // R9-M2 Mobile: Reopening compacted approved handoff prompt disables Submit, streams full 90 KiB prompt
      // via loadHandoffPrompt, and submits the complete 90 KiB prompt!
      const mChunk1 = `M_APPROVED_START:${"M".repeat(45000)}`;
      const mChunk2 = `${"N".repeat(45000)}:M_APPROVED_END`;
      const mFullApproved = `${mChunk1}${mChunk2}`;
      ws.simulateFrame(
        BRIDGE_UI_EVENT,
        JSON.stringify({
          event: "discussionDetail",
          discussion: makeDetail({
            id: "d2",
            topic: "Topic D2",
            summaryRevision: 9,
            handoffSummaryRevision: 9,
            state: "unread_finished",
            resolutionStatus: "verified",
            handoffEligible: true,
            currentBrief: "Mobile ready brief",
            approvedHandoffPrompt: mChunk1.slice(0, 4096),
            approvedHandoffPromptTruncated: true,
            handoffPromptPreview: "Short mobile preview",
            batchedUserDecisions: [],
          }),
        }),
      );
      ws.sent.length = 0;
      const mHandoffOpenBtn = findButtonByText(env.document.getElementById("mobile-discussion-bar"), "Hand off");
      assert.ok(mHandoffOpenBtn && !mHandoffOpenBtn.disabled);
      mHandoffOpenBtn.click();

      const mHandoffSubmit = env.document.getElementById("mobile-handoff-submit-btn");
      const mHandoffPrompt = env.document.getElementById("mobile-handoff-prompt");
      assert.equal(mHandoffSubmit.disabled, true, "R9-M2 mobile: Submit must be disabled while loading full prompt");
      assert.equal(mHandoffPrompt.value, "", "R9-M2 mobile: truncated prefix must not populate editor as complete");
      const mHpReq1 = env.decodedFrames(ws).find((f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "loadHandoffPrompt");
      assert.ok(mHpReq1 && mHpReq1.json.fromField === "approved" && mHpReq1.json.summaryRevision === 9);

      ws.sent.length = 0;
      ws.simulateFrame(
        BRIDGE_UI_EVENT,
        JSON.stringify({
          event: "discussionHandoffPromptPage",
          discussionId: "d2",
          requestId: mHpReq1.json.requestId,
          summaryRevision: 9,
          staleRevision: false,
          field: "approved",
          byteOffset: 0,
          totalBytes: mFullApproved.length,
          chunk: mChunk1,
          hasMore: true,
          nextByteOffset: mChunk1.length,
        }),
      );
      assert.equal(mHandoffSubmit.disabled, true);
      const mHpReq2 = env.decodedFrames(ws).find((f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "loadHandoffPrompt");
      assert.ok(mHpReq2 && mHpReq2.json.fromByteOffset === mChunk1.length);

      ws.sent.length = 0;
      ws.simulateFrame(
        BRIDGE_UI_EVENT,
        JSON.stringify({
          event: "discussionHandoffPromptPage",
          discussionId: "d2",
          requestId: mHpReq2.json.requestId,
          summaryRevision: 9,
          staleRevision: false,
          field: "approved",
          byteOffset: mChunk1.length,
          totalBytes: mFullApproved.length,
          chunk: mChunk2,
          hasMore: false,
          nextByteOffset: mFullApproved.length,
        }),
      );
      assert.equal(mHandoffSubmit.disabled, false);
      assert.equal(mHandoffPrompt.value, mFullApproved);

      // R9-M1 Mobile (Ordering 1: session row ALREADY present when late result arrives):
      // Start handoff on d2 -> authoritative openDiscussionId: "" -> broadcast openDiscussion("d2") ->
      // late discussionHandoffResult(ok=true, sessionId="a1") MUST NOT redirect to a1!
      ws.sent.length = 0;
      mHandoffSubmit.click();
      const mHoAct1 = env.decodedFrames(ws).find((f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "handoff");
      assert.ok(mHoAct1 && mHoAct1.json.prompt === mFullApproved, "R9-M2 mobile: handoff must send complete 90 KiB prompt");

      ws.simulateFrame(
        BRIDGE_PARENT_STATUS,
        JSON.stringify({
          type: "parent.status",
          trayKey: "anonymous:1",
          trayLabel: "tray 1",
          paneView: { focusedPane: "3" },
          panes: [
            { trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "3", busy: true, focused: true, activeTray: true, agentSessionId: "a1" },
          ],
          agentQueue: {
            openDiscussionId: "",
            sessions: [
              { kind: "agent", id: "a1", provider: "codex", providerLabel: "Codex", trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "3", state: "idle", stateLabel: "Idle" },
              { kind: "discussion", id: "d2", topic: "Topic D2", state: "unread_finished", stateLabel: "Unread", summaryRevision: 9 },
            ],
          },
        }),
      );
      ws.simulateFrame(BRIDGE_UI_EVENT, JSON.stringify({ event: "openDiscussion", discussionId: "d2" }));
      ws.simulateFrame(
        BRIDGE_UI_EVENT,
        JSON.stringify({
          event: "discussionHandoffResult",
          requestId: mHoAct1.json.requestId,
          discussionId: "d2",
          ok: true,
          sessionId: "a1",
        }),
      );
      assert.equal(
        env.document.getElementById("mobile-discussion-view").hidden,
        false,
        "R9-M1 mobile (session-before-result): authoritative close + same-discussion reopen must NOT redirect to a1",
      );
      ws.sent.length = 0;
      composeInput.value = "";
      composeForm.dispatchEvent(new FakeEvent("submit", { bubbles: true, cancelable: true }));
      assert.equal(countAnyOutboundWrite(), 0, "R9-M1 mobile (session-before-result): pressing Send must emit ZERO agent input");

      // R9-M1 Mobile (Ordering 2: result arrives BEFORE session row a-new arrives!):
      selectMobileQueueItem(env, "Topic D2");
      ws.simulateFrame(
        BRIDGE_UI_EVENT,
        JSON.stringify({
          event: "discussionDetail",
          discussion: makeDetail({
            id: "d2",
            topic: "Topic D2",
            summaryRevision: 10,
            state: "unread_finished",
            resolutionStatus: "verified",
            handoffEligible: true,
            currentBrief: "Mobile ready brief",
            handoffPromptPreview: "Fresh rev 10 prompt",
          }),
        }),
      );
      findButtonByText(env.document.getElementById("mobile-discussion-bar"), "Hand off").click();
      ws.sent.length = 0;
      mHandoffSubmit.click();
      const mHoAct2 = env.decodedFrames(ws).find((f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "handoff");
      assert.ok(mHoAct2);

      // Authoritative close -> broadcast same-discussion reopen -> late result for a-new -> status introducing a-new!
      ws.simulateFrame(
        BRIDGE_PARENT_STATUS,
        JSON.stringify({
          type: "parent.status",
          trayKey: "anonymous:1",
          trayLabel: "tray 1",
          paneView: { focusedPane: "3" },
          panes: [
            { trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "3", busy: true, focused: true, activeTray: true, agentSessionId: "a1" },
          ],
          agentQueue: {
            openDiscussionId: "",
            sessions: [
              { kind: "agent", id: "a1", provider: "codex", providerLabel: "Codex", trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "3", state: "idle", stateLabel: "Idle" },
              { kind: "discussion", id: "d2", topic: "Topic D2", state: "unread_finished", stateLabel: "Unread", summaryRevision: 10 },
            ],
          },
        }),
      );
      ws.simulateFrame(BRIDGE_UI_EVENT, JSON.stringify({ event: "openDiscussion", discussionId: "d2" }));
      ws.simulateFrame(
        BRIDGE_UI_EVENT,
        JSON.stringify({
          event: "discussionHandoffResult",
          requestId: mHoAct2.json.requestId,
          discussionId: "d2",
          ok: true,
          sessionId: "a-new",
        }),
      );
      ws.simulateFrame(
        BRIDGE_PARENT_STATUS,
        JSON.stringify({
          type: "parent.status",
          trayKey: "anonymous:1",
          trayLabel: "tray 1",
          paneView: { focusedPane: "4" },
          panes: [
            { trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "3", busy: true, focused: false, activeTray: true, agentSessionId: "a1" },
            { trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "4", busy: true, focused: true, activeTray: true, agentSessionId: "a-new" },
          ],
          agentQueue: {
            openDiscussionId: "d2",
            sessions: [
              { kind: "agent", id: "a1", provider: "codex", providerLabel: "Codex", trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "3", state: "idle", stateLabel: "Idle" },
              { kind: "agent", id: "a-new", provider: "codex", providerLabel: "Codex", trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "4", state: "working", stateLabel: "Working" },
              { kind: "discussion", id: "d2", topic: "Topic D2", state: "unread_finished", stateLabel: "Unread", summaryRevision: 10 },
            ],
          },
        }),
      );
      assert.equal(
        env.document.getElementById("mobile-discussion-view").hidden,
        false,
        "R9-M1 mobile (result-before-session): authoritative close + same-discussion reopen must NOT redirect when a-new arrives",
      );
      ws.sent.length = 0;
      composeInput.value = "";
      composeForm.dispatchEvent(new FakeEvent("submit", { bubbles: true, cancelable: true }));
      assert.equal(countAnyOutboundWrite(), 0, "R9-M1 mobile (result-before-session): pressing Send must emit ZERO agent input");
    } finally {
      env.cleanup();
    }
  }
}

async function testDesktopAndMobileRound10Hardening() {
  const makeDetail = (overrides = {}) => ({
    id: "d1",
    topic: "Topic D1",
    workspacePath: "/tmp/proj",
    isGitRepository: true,
    state: "needs_action",
    stateLabel: "Action",
    resolutionStatus: "needsUserDecision",
    resolutionLabel: "Needs decision",
    summaryRevision: 5,
    turnCount: 2,
    participants: [
      { wire: "antigravity", label: "Agy" },
      { wire: "codex", label: "Codex" },
    ],
    currentBrief: "Brief",
    points: [],
    batchedUserDecisions: [],
    totalBatchedUserDecisions: 0,
    decisionsTruncated: false,
    handoffEligible: false,
    ...overrides,
  });

  // ---------------------------------------------------------------------------
  // 1. Desktop R10-H1 (Full compiled client_js + discussion_js):
  //    Broadcast openDiscussion(d1) + detail AND authoritative parent.status
  //    openDiscussionId="d1" + detail while d2 composer has focus MUST blur
  //    nudgeInput, leave d1's parked text/decisions inactive, and emit ZERO
  //    nudge on Enter; explicit local click on d1 restores d1's parked draft!
  // ---------------------------------------------------------------------------
  {
    const env = createBrowserEnv(BROWSER_HTML);
    try {
      vm.runInContext(BROWSER_CLIENT_JS, env.ctx);
      await new Promise((resolve) => setImmediate(resolve));
      const ws = env.sockets[0];
      assert.ok(ws, "R10-H1 desktop: expected WebSocket connection");
      ws.simulateOpen();

      const queueListEl = env.document.getElementById("agent-queue-list");
      const panelEl = env.document.getElementById("discussion-panel");
      const bodyEl = env.document.getElementById("discussion-body");
      const chipsEl = env.document.getElementById("discussion-composer-chips");
      const nudgeInput = env.document.getElementById("discussion-nudge-input");

      const emitDesktopStatus = (openDiscId) => {
        ws.simulateFrame(
          BRIDGE_PARENT_STATUS,
          JSON.stringify({
            type: "parent.status",
            trayKey: "anonymous:1",
            trayLabel: "tray 1",
            overlay: "none",
            paneView: { focusedPane: "1" },
            agentQueue: {
              sidePaneOpen: true,
              openDiscussionId: openDiscId,
              sessions: [
                {
                  kind: "discussion",
                  id: "d1",
                  topic: "Topic D1",
                  state: "needs_action",
                  stateLabel: "Action",
                  summaryRevision: 5,
                },
                {
                  kind: "discussion",
                  id: "d2",
                  topic: "Topic D2",
                  state: "needs_action",
                  stateLabel: "Action",
                  summaryRevision: 3,
                },
              ],
            },
          }),
        );
      };
      const clickDesktopDiscussionRow = (discId) => {
        const row = queueListEl.querySelectorAll(".agent-queue-discussion").find(
          (el) => el.dataset?.discussionId === discId,
        );
        assert.ok(row, `R10-H1 desktop: expected side-pane row for ${discId}`);
        row.click();
      };
      const d1Detail = makeDetail({
        id: "d1",
        topic: "Topic D1",
        summaryRevision: 5,
        batchedUserDecisions: [
          {
            id: "u1",
            question: "Pick storage?",
            options: ["KEEP", "DROP"],
            optionTokens: ["tok-keep-d1", "tok-drop-d1"],
            optionsTruncated: false,
            textTruncated: false,
          },
        ],
        totalBatchedUserDecisions: 1,
      });
      const d2Detail = makeDetail({
        id: "d2",
        topic: "Topic D2",
        summaryRevision: 3,
      });

      emitDesktopStatus("");

      // 1. Explicitly select d1 locally, type "d1 unsent" AND select DROP.
      clickDesktopDiscussionRow("d1");
      ws.simulateFrame(BRIDGE_UI_EVENT, JSON.stringify({ event: "discussionDetail", discussion: d1Detail }));
      assert.equal(panelEl.hidden, false);
      nudgeInput.value = "d1 unsent";
      nudgeInput.dispatchEvent(new FakeEvent("input"));
      const d1DropBtn = findButtonByText(bodyEl, "DROP");
      assert.ok(d1DropBtn);
      d1DropBtn.click();
      assert.equal(chipsEl.hidden, false);

      // 2. Explicitly select d2 locally, focus composer, type "d2 working".
      clickDesktopDiscussionRow("d2");
      ws.simulateFrame(BRIDGE_UI_EVENT, JSON.stringify({ event: "discussionDetail", discussion: d2Detail }));
      nudgeInput.focus();
      assert.equal(env.document.activeElement, nudgeInput);
      nudgeInput.value = "d2 working";
      nudgeInput.dispatchEvent(new FakeEvent("input"));

      // 3a. Broadcast openDiscussion("d1") + d1 detail -> MUST blur nudgeInput, stay empty, emit ZERO nudge on Enter!
      ws.sent.length = 0;
      ws.simulateFrame(BRIDGE_UI_EVENT, JSON.stringify({ event: "openDiscussion", discussionId: "d1" }));
      ws.simulateFrame(BRIDGE_UI_EVENT, JSON.stringify({ event: "discussionDetail", discussion: d1Detail }));
      assert.notEqual(
        env.document.activeElement,
        nudgeInput,
        "R10-H1 desktop (broadcast): external switch must blur focused composer",
      );
      assert.equal(nudgeInput.value, "", "R10-H1 desktop (broadcast): parked text draft must NOT auto-activate");
      assert.equal(chipsEl.hidden, true, "R10-H1 desktop (broadcast): parked decision chips must NOT auto-activate");
      env.document.activeElement.dispatchEvent(
        new FakeEvent("keydown", { key: "Enter", bubbles: true, cancelable: true }),
      );
      assert.equal(
        env.decodedFrames(ws).filter((f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "nudge").length,
        0,
        "R10-H1 desktop (broadcast): Enter on activeElement must emit ZERO nudge frames",
      );

      // 3b. Switch locally back to d2 (verifies d2 draft preserved), focus composer, then trigger
      //     authoritative status openDiscussionId="d1" + d1 detail -> MUST also block unintended submission!
      clickDesktopDiscussionRow("d2");
      ws.simulateFrame(BRIDGE_UI_EVENT, JSON.stringify({ event: "discussionDetail", discussion: d2Detail }));
      assert.equal(nudgeInput.value, "d2 working", "R10-H1 desktop: d2 draft must be preserved across external switch");
      nudgeInput.focus();
      ws.sent.length = 0;
      emitDesktopStatus("d1");
      ws.simulateFrame(BRIDGE_UI_EVENT, JSON.stringify({ event: "discussionDetail", discussion: d1Detail }));
      assert.notEqual(
        env.document.activeElement,
        nudgeInput,
        "R10-H1 desktop (status): authoritative external switch must blur focused composer",
      );
      assert.equal(nudgeInput.value, "", "R10-H1 desktop (status): parked text draft must NOT auto-activate");
      assert.equal(chipsEl.hidden, true, "R10-H1 desktop (status): parked decision chips must NOT auto-activate");
      env.document.activeElement.dispatchEvent(
        new FakeEvent("keydown", { key: "Enter", bubbles: true, cancelable: true }),
      );
      assert.equal(
        env.decodedFrames(ws).filter((f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "nudge").length,
        0,
        "R10-H1 desktop (status): Enter on activeElement must emit ZERO nudge frames",
      );

      // 3c. Explicit local click on d1 row MUST restore BOTH d1's parked text AND parked DROP selection!
      clickDesktopDiscussionRow("d1");
      assert.equal(nudgeInput.value, "d1 unsent", "R10-H1 desktop: explicit local click restores parked text");
      assert.equal(chipsEl.hidden, false, "R10-H1 desktop: explicit local click restores parked decision selection");
    } finally {
      env.cleanup();
    }
  }

  // ---------------------------------------------------------------------------
  // 2. Desktop R10-M4 & R10-M5 (Malformed prompt chunks, missing initial token,
  //    and omitted response revision MUST be rejected cleanly!)
  // ---------------------------------------------------------------------------
  {
    const env = createBrowserEnv(BROWSER_HTML);
    try {
      vm.runInContext(
        `${BROWSER_DISCUSSION_JS}\nwindow.__createDiscussionController = createDiscussionController;`,
        env.ctx,
      );
      const sentDiscussion = [];
      const controller = env.window.__createDiscussionController({
        sendDiscussionAction: (payload) => {
          sentDiscussion.push(payload);
          return true;
        },
        getActiveOverlay: () => "none",
      });
      const bodyEl = env.document.getElementById("discussion-body");
      const handoffSubmitBtn = env.document.getElementById("discussion-handoff-submit");

      controller.openDiscussion("d-m45");
      const makeM45Detail = (overrides = {}) => makeDetail({
        id: "d-m45",
        summaryRevision: 7,
        handoffSummaryRevision: 7,
        handoffEligible: true,
        approvedHandoffPrompt: "SHORT_COMPACTED",
        approvedHandoffPromptTruncated: true,
        batchedUserDecisions: [
          {
            id: "u",
            question: "Which action?",
            options: ["KEEP..."],
            optionTokens: ["tok-keep"],
            optionsElided: true,
            optionsTruncated: true,
          },
        ],
        totalBatchedUserDecisions: 1,
        decisionsTruncated: true,
        ...overrides,
      });
      env.window.dispatchEvent(new FakeCustomEvent("moe-ui-event", { detail: { event: "discussionDetail", discussion: makeM45Detail() } }));

      // R10-M5 Case A (Desktop): Missing response summaryRevision MUST be rejected!
      sentDiscussion.length = 0;
      findButtonByText(bodyEl, "Load full decisions").click();
      const decReqNoRev = sentDiscussion.find((a) => a.action === "loadDecisions");
      assert.ok(decReqNoRev);
      sentDiscussion.length = 0;
      env.window.dispatchEvent(
        new FakeCustomEvent("moe-ui-event", {
          detail: {
            event: "discussionDecisionsPage",
            discussionId: "d-m45",
            requestId: decReqNoRev.requestId,
            fromIndex: 0,
            totalDecisions: 1,
            nextIndex: 1,
            hasMore: false,
            decisions: [{ id: "u", question: "Which action?", options: ["KEEP"], optionTokens: ["tok-keep"], optionsTruncated: false }],
          },
        }),
      );
      assert.ok(
        sentDiscussion.some((a) => a.action === "refreshDetail" && a.discussionId === "d-m45"),
        "R10-M5 desktop: omitted summaryRevision must be rejected with refreshDetail",
      );
      const disabledAfterNoRev = findButtonByText(bodyEl, "KEEP");
      assert.ok(!disabledAfterNoRev || disabledAfterNoRev.disabled, "R10-M5 desktop: options must stay disabled");

      // R10-M5 Case B (Desktop): Missing initial optionToken followed by replacement DROP token MUST be rejected!
      env.window.dispatchEvent(new FakeCustomEvent("moe-ui-event", { detail: { event: "discussionDetail", discussion: makeM45Detail() } }));
      sentDiscussion.length = 0;
      findButtonByText(bodyEl, "Load full decisions").click();
      const decReqNoTok = sentDiscussion.find((a) => a.action === "loadDecisions");
      assert.ok(decReqNoTok);
      sentDiscussion.length = 0;
      env.window.dispatchEvent(
        new FakeCustomEvent("moe-ui-event", {
          detail: {
            event: "discussionDecisionsPage",
            discussionId: "d-m45",
            requestId: decReqNoTok.requestId,
            summaryRevision: 7,
            fromIndex: 0,
            fromOptionIndex: 0,
            fromField: "",
            fromByteOffset: 0,
            totalDecisions: 1,
            nextIndex: 0,
            nextOptionIndex: 0,
            nextField: "option",
            nextByteOffset: 4,
            hasMore: true,
            decisions: [{
              id: "u",
              question: "Which action?",
              options: ["KEEP"],
              optionTokens: [],
              optionStartIndex: 0,
              totalOptions: 1,
              optionByteOffset: 0,
              optionTotalBytes: 8,
              optionsTruncated: true,
            }],
          },
        }),
      );
      assert.ok(
        sentDiscussion.some((a) => a.action === "refreshDetail" && a.discussionId === "d-m45"),
        "R10-M5 desktop: missing initial optionToken on partial option must be rejected immediately",
      );

      // R10-M4 Case A (Desktop): Premature final prompt chunk (totalBytes=90000, chunk="KEEP", hasMore=false) rejected!
      const headerActions = env.document.getElementById("discussion-header-actions");
      const openHandoffAndGetReq = () => {
        env.window.dispatchEvent(new FakeCustomEvent("moe-ui-event", { detail: { event: "discussionDetail", discussion: makeM45Detail() } }));
        sentDiscussion.length = 0;
        findButtonByText(headerActions, "Hand off").click();
        const req = sentDiscussion.find((a) => a.action === "loadHandoffPrompt");
        assert.ok(req);
        return req;
      };
      const hpPremature = openHandoffAndGetReq();
      sentDiscussion.length = 0;
      env.window.dispatchEvent(
        new FakeCustomEvent("moe-ui-event", {
          detail: {
            event: "discussionHandoffPromptPage",
            discussionId: "d-m45",
            requestId: hpPremature.requestId,
            summaryRevision: 7,
            field: "approved",
            byteOffset: 0,
            totalBytes: 90000,
            chunk: "KEEP",
            hasMore: false,
            nextByteOffset: 4,
          },
        }),
      );
      assert.equal(handoffSubmitBtn.disabled, true, "R10-M4 desktop: premature final prompt chunk must keep Submit disabled");
      assert.ok(sentDiscussion.some((a) => a.action === "refreshDetail"));

      // R10-M4 Case B (Desktop): Continuation skipping 4 bytes (nextByteOffset=8 for 4-byte chunk) rejected!
      const hpSkip = openHandoffAndGetReq();
      sentDiscussion.length = 0;
      env.window.dispatchEvent(
        new FakeCustomEvent("moe-ui-event", {
          detail: {
            event: "discussionHandoffPromptPage",
            discussionId: "d-m45",
            requestId: hpSkip.requestId,
            summaryRevision: 7,
            field: "approved",
            byteOffset: 0,
            totalBytes: 90000,
            chunk: "KEEP",
            hasMore: true,
            nextByteOffset: 8,
          },
        }),
      );
      assert.equal(handoffSubmitBtn.disabled, true, "R10-M4 desktop: skipped nextByteOffset must keep Submit disabled");
      assert.ok(sentDiscussion.some((a) => a.action === "refreshDetail"));

      // R10-M4 Case C (Desktop): Omitted summaryRevision on prompt page rejected!
      const hpNoRev = openHandoffAndGetReq();
      sentDiscussion.length = 0;
      env.window.dispatchEvent(
        new FakeCustomEvent("moe-ui-event", {
          detail: {
            event: "discussionHandoffPromptPage",
            discussionId: "d-m45",
            requestId: hpNoRev.requestId,
            field: "approved",
            byteOffset: 0,
            totalBytes: 4,
            chunk: "KEEP",
            hasMore: false,
            nextByteOffset: 4,
          },
        }),
      );
      assert.equal(handoffSubmitBtn.disabled, true, "R10-M4 desktop: omitted summaryRevision must keep Submit disabled");
      assert.ok(sentDiscussion.some((a) => a.action === "refreshDetail"));
    } finally {
      env.cleanup();
    }
  }

  // ---------------------------------------------------------------------------
  // 3. Mobile R10-H2, R10-M1, R10-M4, and R10-M5:
  //    - R10-H2: Broadcast, reconnect (d1+d2 present), broadcast-before-removal,
  //      and parked custom-answer + unrelated follow-up MUST keep parked
  //      decisions inactive until explicit local reselection!
  //    - R10-M1: Single status frame delivering BOTH handoff session a1 AND a
  //      different nonempty openDiscussionId="d2" MUST NOT redirect to a1!
  //    - R10-M4 & R10-M5: Malformed prompt chunks, missing initial token, and
  //      omitted response revisions MUST be rejected cleanly on Mobile too!
  // ---------------------------------------------------------------------------
  {
    const env = createBrowserEnv(MOBILE_HTML);
    try {
      vm.runInContext(MOBILE_JS, env.ctx);
      let ws = env.sockets[0];
      ws.simulateOpen();
      const BROWSER_AGENT_ACTION = "B";
      const composeInput = env.document.getElementById("mobile-compose-input");
      const composeForm = env.document.getElementById("mobile-compose-form");
      const discBody = env.document.getElementById("mobile-discussion-body");
      const discChips = env.document.getElementById("mobile-discussion-chips");
      const mHandoffSubmit = env.document.getElementById("mobile-handoff-submit-btn");

      const statusPayload = (openDiscId, extraSessions = [], extraPanes = [], includeD1 = true) =>
        JSON.stringify({
          type: "parent.status",
          trayKey: "anonymous:1",
          trayLabel: "tray 1",
          paneView: { focusedPane: "1" },
          panes: [
            { trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "1", busy: false, focused: true, activeTray: true },
            ...extraPanes,
          ],
          agentQueue: {
            openDiscussionId: openDiscId,
            sessions: [
              ...(includeD1
                ? [{ kind: "discussion", id: "d1", topic: "Topic D1", state: "unread_finished", stateLabel: "Unread", summaryRevision: 4 }]
                : []),
              { kind: "discussion", id: "d2", topic: "Topic D2", state: "needs_action", stateLabel: "Action", summaryRevision: 5 },
              ...extraSessions,
            ],
          },
        });
      const d1Detail = makeDetail({
        id: "d1",
        topic: "Topic D1",
        summaryRevision: 4,
        state: "unread_finished",
        resolutionStatus: "verified",
        handoffEligible: true,
        currentBrief: "Ready brief for D1",
        handoffPromptPreview: "Ship D1 cleanly",
      });
      const d2Detail = makeDetail({
        id: "d2",
        topic: "Topic D2",
        summaryRevision: 5,
        batchedUserDecisions: [
          {
            id: "u",
            question: "Choose fate?",
            options: ["KEEP", "DROP"],
            optionTokens: ["aaaa111122223333", "f3062ed5516c2552"],
            optionsTruncated: false,
            textTruncated: false,
          },
        ],
        totalBatchedUserDecisions: 1,
      });
      const countNudges = (sock) =>
        env.decodedFrames(sock).filter((f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "nudge").length;

      ws.simulateFrame(BRIDGE_PARENT_STATUS, statusPayload("d2"));

      // Park DROP option + unsent draft on d2, then explicitly navigate to d1!
      selectMobileQueueItem(env, "Topic D2");
      ws.simulateFrame(BRIDGE_UI_EVENT, JSON.stringify({ event: "discussionDetail", discussion: d2Detail }));
      findButtonByText(discBody, "DROP").click();
      composeInput.value = "d2 parked text";
      composeInput.dispatchEvent(new FakeEvent("input"));
      assert.equal(discChips.hidden, false);

      selectMobileQueueItem(env, "Topic D1");
      ws.simulateFrame(BRIDGE_UI_EVENT, JSON.stringify({ event: "discussionDetail", discussion: d1Detail }));

      // R10-H2 Variant 1: Broadcast reopening d2 -> textarea empty, chips hidden, Send emits ZERO nudges!
      ws.sent.length = 0;
      ws.simulateFrame(BRIDGE_UI_EVENT, JSON.stringify({ event: "openDiscussion", discussionId: "d2" }));
      ws.simulateFrame(BRIDGE_UI_EVENT, JSON.stringify({ event: "discussionDetail", discussion: d2Detail }));
      assert.equal(composeInput.value, "");
      assert.equal(discChips.hidden, true, "R10-H2 Variant 1: parked DROP chip must NOT appear after broadcast");
      assert.equal(findButtonByText(discBody, "DROP").classList.contains("active"), false);
      composeForm.dispatchEvent(new FakeEvent("submit", { bubbles: true, cancelable: true }));
      assert.equal(countNudges(ws), 0, "R10-H2 Variant 1: pressing Send must emit ZERO nudges");

      // R10-H2 Variant 2: Reconnect with BOTH d1 and d2 present and openDiscussionId="d2" -> ZERO nudges!
      selectMobileQueueItem(env, "Topic D1");
      ws.simulateFrame(BRIDGE_UI_EVENT, JSON.stringify({ event: "discussionDetail", discussion: d1Detail }));
      const prevSockR10 = env.sockets.length;
      ws.simulateClose();
      for (let i = 0; i < 20 && env.sockets.length === prevSockR10; ++i) {
        await new Promise((resolve) => setTimeout(resolve, 15));
      }
      assert.ok(env.sockets.length > prevSockR10);
      ws = env.sockets[env.sockets.length - 1];
      ws.simulateOpen();
      ws.simulateFrame(BRIDGE_PARENT_STATUS, statusPayload("d2"));
      ws.simulateFrame(BRIDGE_UI_EVENT, JSON.stringify({ event: "discussionDetail", discussion: d2Detail }));
      ws.sent.length = 0;
      assert.equal(composeInput.value, "");
      assert.equal(discChips.hidden, true, "R10-H2 Variant 2: reconnect must NOT activate parked DROP");
      composeForm.dispatchEvent(new FakeEvent("submit", { bubbles: true, cancelable: true }));
      assert.equal(countNudges(ws), 0, "R10-H2 Variant 2: pressing Send after reconnect must emit ZERO nudges");

      // R10-H2 Variant 3: Broadcast openDiscussion("d2") BEFORE authoritative removal of d1 -> ZERO nudges!
      selectMobileQueueItem(env, "Topic D1");
      ws.simulateFrame(BRIDGE_UI_EVENT, JSON.stringify({ event: "discussionDetail", discussion: d1Detail }));
      ws.simulateFrame(BRIDGE_UI_EVENT, JSON.stringify({ event: "openDiscussion", discussionId: "d2" }));
      ws.simulateFrame(BRIDGE_UI_EVENT, JSON.stringify({ event: "discussionDetail", discussion: d2Detail }));
      ws.simulateFrame(BRIDGE_PARENT_STATUS, statusPayload("d2", [], [], false));
      ws.sent.length = 0;
      assert.equal(discChips.hidden, true, "R10-H2 Variant 3: broadcast before d1 removal must NOT activate parked DROP");
      composeForm.dispatchEvent(new FakeEvent("submit", { bubbles: true, cancelable: true }));
      assert.equal(countNudges(ws), 0, "R10-H2 Variant 3: pressing Send must emit ZERO nudges");

      // Restore d1 in status for Variant 4 (custom-answer variant).
      ws.simulateFrame(BRIDGE_PARENT_STATUS, statusPayload("d2"));
      selectMobileQueueItem(env, "Topic D2");
      // Explicit local reselection restored parked DROP -> click DROP to toggle off, then select "Answer in nudge"!
      assert.equal(discChips.hidden, false, "R10-H2 Control: explicit local reselection restores parked DROP");
      findButtonByText(discBody, "DROP").click();
      findButtonByText(discBody, "Answer in nudge").click();
      assert.equal(discChips.hidden, false);

      selectMobileQueueItem(env, "Topic D1");
      ws.simulateFrame(BRIDGE_UI_EVENT, JSON.stringify({ event: "discussionDetail", discussion: d1Detail }));
      ws.simulateFrame(BRIDGE_UI_EVENT, JSON.stringify({ event: "openDiscussion", discussionId: "d2" }));
      ws.simulateFrame(BRIDGE_UI_EVENT, JSON.stringify({ event: "discussionDetail", discussion: d2Detail }));
      assert.equal(discChips.hidden, true, "R10-H2 Variant 4: parked custom-answer marker must stay inactive");
      ws.sent.length = 0;
      composeInput.value = "unrelated follow-up";
      composeForm.dispatchEvent(new FakeEvent("submit", { bubbles: true, cancelable: true }));
      const followUpNudges = env.decodedFrames(ws).filter(
        (f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "nudge",
      );
      assert.equal(followUpNudges.length, 1);
      assert.equal(followUpNudges[0].json.message, "unrelated follow-up");
      assert.deepEqual(
        followUpNudges[0].json.answeredDecisionIds,
        [],
        "R10-H2 Variant 4: unrelated follow-up must NOT close parked custom answer 'u'",
      );
      ws.simulateFrame(
        BRIDGE_UI_EVENT,
        JSON.stringify({
          event: "discussionNudgeResult",
          requestId: followUpNudges[0].json.requestId,
          discussionId: "d2",
          ok: true,
        }),
      );

      // R10-M1: Single authoritative status delivering BOTH handoff session a1 AND openDiscussionId="d2"
      // MUST NOT redirect mobile to a1!
      selectMobileQueueItem(env, "Topic D1");
      ws.simulateFrame(BRIDGE_UI_EVENT, JSON.stringify({ event: "discussionDetail", discussion: d1Detail }));
      findButtonByText(env.document.getElementById("mobile-discussion-bar"), "Hand off").click();
      ws.sent.length = 0;
      mHandoffSubmit.click();
      const hoReq = env.decodedFrames(ws).find((f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "handoff");
      assert.ok(hoReq);
      ws.simulateFrame(
        BRIDGE_UI_EVENT,
        JSON.stringify({
          event: "discussionHandoffResult",
          requestId: hoReq.json.requestId,
          discussionId: "d1",
          ok: true,
          sessionId: "a1",
        }),
      );
      ws.simulateFrame(
        BRIDGE_PARENT_STATUS,
        statusPayload(
          "d2",
          [{ kind: "agent", id: "a1", provider: "codex", providerLabel: "Codex", trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "2", state: "working", stateLabel: "Working" }],
          [{ trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "2", busy: true, focused: true, activeTray: true, agentSessionId: "a1" }],
        ),
      );
      assert.equal(
        env.document.getElementById("mobile-discussion-view").hidden,
        false,
        "R10-M1: combined session a1 + openDiscussionId='d2' must NOT hide discussion view or redirect to a1",
      );
      ws.sent.length = 0;
      composeInput.value = "";
      composeForm.dispatchEvent(new FakeEvent("submit", { bubbles: true, cancelable: true }));
      assert.equal(
        env.decodedFrames(ws).filter(
          (f) => (f.kind === BROWSER_AGENT_ACTION && f.json?.action === "sendInput") ||
                 f.kind === BROWSER_PANE_INPUT || f.kind === BROWSER_KEY_INPUT,
        ).length,
        0,
        "R10-M1: pressing Send must emit ZERO input to a1",
      );

      // R10-M4 & R10-M5 (Mobile): Malformed prompt chunks, missing initial token, and omitted revision rejected!
      const mTruncDetail = makeDetail({
        id: "d1",
        topic: "Topic D1",
        summaryRevision: 8,
        handoffSummaryRevision: 8,
        handoffEligible: true,
        approvedHandoffPrompt: "SHORT",
        approvedHandoffPromptTruncated: true,
        batchedUserDecisions: [
          {
            id: "u",
            question: "Pick?",
            options: ["KEEP..."],
            optionTokens: ["tok-keep"],
            optionsElided: true,
            optionsTruncated: true,
          },
        ],
        totalBatchedUserDecisions: 1,
        decisionsTruncated: true,
      });
      ws.simulateFrame(BRIDGE_UI_EVENT, JSON.stringify({ event: "discussionDetail", discussion: mTruncDetail }));

      // Omitted summaryRevision on mobile discussionDecisionsPage rejected!
      ws.sent.length = 0;
      findButtonByText(discBody, "Load full decisions").click();
      const mDecNoRev = env.decodedFrames(ws).find((f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "loadDecisions");
      assert.ok(mDecNoRev);
      ws.sent.length = 0;
      ws.simulateFrame(
        BRIDGE_UI_EVENT,
        JSON.stringify({
          event: "discussionDecisionsPage",
          discussionId: "d1",
          requestId: mDecNoRev.json.requestId,
          fromIndex: 0,
          totalDecisions: 1,
          nextIndex: 1,
          hasMore: false,
          decisions: [{ id: "u", question: "Pick?", options: ["KEEP"], optionTokens: ["tok-keep"], optionsTruncated: false }],
        }),
      );
      assert.ok(
        env.decodedFrames(ws).some((f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "refreshDetail"),
        "R10-M5 mobile: omitted summaryRevision must be rejected with refreshDetail",
      );

      // Missing initial optionToken on mobile partial decision rejected!
      ws.simulateFrame(BRIDGE_UI_EVENT, JSON.stringify({ event: "discussionDetail", discussion: mTruncDetail }));
      ws.sent.length = 0;
      findButtonByText(discBody, "Load full decisions").click();
      const mDecNoTok = env.decodedFrames(ws).find((f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "loadDecisions");
      assert.ok(mDecNoTok);
      ws.sent.length = 0;
      ws.simulateFrame(
        BRIDGE_UI_EVENT,
        JSON.stringify({
          event: "discussionDecisionsPage",
          discussionId: "d1",
          requestId: mDecNoTok.json.requestId,
          summaryRevision: 8,
          fromIndex: 0,
          fromOptionIndex: 0,
          fromField: "",
          fromByteOffset: 0,
          totalDecisions: 1,
          nextIndex: 0,
          nextOptionIndex: 0,
          nextField: "option",
          nextByteOffset: 4,
          hasMore: true,
          decisions: [{
            id: "u",
            question: "Pick?",
            options: ["KEEP"],
            optionTokens: [],
            optionStartIndex: 0,
            totalOptions: 1,
            optionByteOffset: 0,
            optionTotalBytes: 8,
            optionsTruncated: true,
          }],
        }),
      );
      assert.ok(
        env.decodedFrames(ws).some((f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "refreshDetail"),
        "R10-M5 mobile: missing initial optionToken on partial option must be rejected",
      );

      // Mobile R10-M4: Premature final prompt chunk, skipped nextByteOffset, and omitted revision rejected!
      const openMobileHandoffAndGetReq = () => {
        ws.simulateFrame(BRIDGE_UI_EVENT, JSON.stringify({ event: "discussionDetail", discussion: mTruncDetail }));
        ws.sent.length = 0;
        findButtonByText(env.document.getElementById("mobile-discussion-bar"), "Hand off").click();
        const req = env.decodedFrames(ws).find((f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "loadHandoffPrompt");
        assert.ok(req);
        return req.json;
      };
      const mHpPremature = openMobileHandoffAndGetReq();
      ws.sent.length = 0;
      ws.simulateFrame(
        BRIDGE_UI_EVENT,
        JSON.stringify({
          event: "discussionHandoffPromptPage",
          discussionId: "d1",
          requestId: mHpPremature.requestId,
          summaryRevision: 8,
          field: "approved",
          byteOffset: 0,
          totalBytes: 90000,
          chunk: "KEEP",
          hasMore: false,
          nextByteOffset: 4,
        }),
      );
      assert.equal(mHandoffSubmit.disabled, true, "R10-M4 mobile: premature final chunk must keep Submit disabled");

      const mHpSkip = openMobileHandoffAndGetReq();
      ws.sent.length = 0;
      ws.simulateFrame(
        BRIDGE_UI_EVENT,
        JSON.stringify({
          event: "discussionHandoffPromptPage",
          discussionId: "d1",
          requestId: mHpSkip.requestId,
          summaryRevision: 8,
          field: "approved",
          byteOffset: 0,
          totalBytes: 90000,
          chunk: "KEEP",
          hasMore: true,
          nextByteOffset: 8,
        }),
      );
      assert.equal(mHandoffSubmit.disabled, true, "R10-M4 mobile: skipped nextByteOffset must keep Submit disabled");

      const mHpNoRev = openMobileHandoffAndGetReq();
      ws.sent.length = 0;
      ws.simulateFrame(
        BRIDGE_UI_EVENT,
        JSON.stringify({
          event: "discussionHandoffPromptPage",
          discussionId: "d1",
          requestId: mHpNoRev.requestId,
          field: "approved",
          byteOffset: 0,
          totalBytes: 4,
          chunk: "KEEP",
          hasMore: false,
          nextByteOffset: 4,
        }),
      );
      assert.equal(mHandoffSubmit.disabled, true, "R10-M4 mobile: omitted summaryRevision must keep Submit disabled");
    } finally {
      env.cleanup();
    }
  }
}

async function testDesktopAndMobileRound11Hardening() {
  const BROWSER_AGENT_ACTION = "B";
  const makeDetail = (overrides = {}) => ({
    id: "d1",
    topic: "Topic D1",
    workspacePath: "/tmp/ws",
    trayKey: "anonymous:1",
    trayLabel: "tray 1",
    isGitRepository: false,
    participants: [
      { wire: "antigravity", label: "Agy" },
      { wire: "codex", label: "Codex" },
    ],
    state: "needs_action",
    stateLabel: "Action",
    resolutionStatus: "needs_user_decision",
    resolutionLabel: "Needs decision",
    summaryRevision: 5,
    briefRevision: 1,
    burstNumber: 1,
    burstTurnsCompleted: 2,
    totalTurns: 2,
    currentBrief: "Brief",
    currentPoints: [],
    currentStances: [],
    currentRefs: [],
    workingAssumptions: [],
    batchedUserDecisions: [],
    totalBatchedUserDecisions: 0,
    decisionsTruncated: false,
    curatedTrail: [],
    handoffEligible: true,
    handoffPromptPreview: "Preview prompt",
    ...overrides,
  });

  const installNativeTextareaNormalization = (textarea) => {
    let raw = String(textarea.value || "");
    Object.defineProperty(textarea, "value", {
      configurable: true,
      get() {
        return raw;
      },
      set(next) {
        // HTML <textarea> API value contract: CRLF and standalone CR normalize to LF.
        raw = String(next ?? "").replace(/\r\n/g, "\n").replace(/\r/g, "\n");
      },
    });
  };

  // ---------------------------------------------------------------------------
  // 1. Mobile R11-H1: Unbound pre-authority composer text & pending keybar
  //    gestures across ALL automatic initial selection orderings (direct agent,
  //    direct shell, minimal -> agent/shell, empty list -> agent/shell) plus
  //    keybar press before authority or across destination change, while
  //    preserving master cfa7741 keybar drag-to-scroll behavior!
  // ---------------------------------------------------------------------------
  const runMobileInitialBarrierCase = async ({ mode, prelude }) => {
    const env = createBrowserEnv(MOBILE_HTML);
    try {
      vm.runInContext(MOBILE_JS, env.ctx);
      await new Promise((resolve) => setImmediate(resolve));
      const ws = env.sockets[0];
      assert.ok(ws, `R11-H1 (${mode}/${prelude}): expected WebSocket`);
      ws.simulateOpen();

      const composeForm = env.document.getElementById("mobile-compose-form");
      const composeInput = env.document.getElementById("mobile-compose-input");
      const composeSendBtn = env.document.getElementById("mobile-compose-send");
      const enterBtn = env.document.getElementById("mobile-keybar").querySelector('button[data-key="enter"]');
      assert.ok(enterBtn);

      // Before authoritative destination exists, composer, send, and keybar start disabled.
      assert.equal(composeInput.disabled, true, `R11-H1 (${mode}/${prelude}): composeInput must start disabled`);
      assert.equal(composeSendBtn.disabled, true, `R11-H1 (${mode}/${prelude}): send button must start disabled`);
      assert.equal(enterBtn.disabled, true, `R11-H1 (${mode}/${prelude}): keybar must start disabled`);

      if (prelude === "minimal") {
        ws.simulateFrame(
          BRIDGE_PARENT_STATUS,
          JSON.stringify({
            type: "parent.status",
            statusTruncated: true,
            trayKey: "anonymous:1",
            trayLabel: "tray 1",
          }),
        );
      } else if (prelude === "empty") {
        ws.simulateFrame(
          BRIDGE_PARENT_STATUS,
          JSON.stringify({
            type: "parent.status",
            trayKey: "anonymous:1",
            trayLabel: "tray 1",
            overlay: "none",
            paneView: { focusedPane: "1" },
            agentQueue: { sidePaneOpen: true, openDiscussionId: "", sessions: [] },
            panes: [],
          }),
        );
      }

      // Adversarially set unbound composer text + focus AND press Enter keybar button before
      // authoritative destination auto-selection (even forcing button enabled to test JS guards!).
      composeInput.focus();
      composeInput.value = "private draft before authority";
      enterBtn.disabled = false;
      enterBtn.dispatchEvent(new FakeEvent("pointerdown", {
        pointerId: 11,
        pointerType: "touch",
        isPrimary: true,
        clientX: 10,
        clientY: 10,
        bubbles: true,
        cancelable: true,
      }));

      ws.sent.length = 0;
      const agentRow = {
        kind: "agent",
        id: "a1",
        provider: "codex",
        providerLabel: "Codex",
        trayKey: "anonymous:1",
        trayLabel: "tray 1",
        paneId: "1",
        state: "idle",
        stateLabel: "Idle",
      };
      const shellPane = {
        trayKey: "anonymous:1",
        trayLabel: "tray 1",
        paneId: "1",
        busy: mode === "agent",
        focused: true,
        activeTray: true,
        ...(mode === "agent" ? { agentSessionId: "a1" } : {}),
      };
      ws.simulateFrame(
        BRIDGE_PARENT_STATUS,
        JSON.stringify({
          type: "parent.status",
          trayKey: "anonymous:1",
          trayLabel: "tray 1",
          overlay: "none",
          paneView: { focusedPane: "1" },
          agentQueue: {
            sidePaneOpen: true,
            openDiscussionId: "",
            sessions: mode === "agent" ? [agentRow] : [],
          },
          panes: [shellPane],
        }),
      );

      // Composer text must be cleared and blurred after automatic selection.
      assert.equal(composeInput.value, "", `R11-H1 (${mode}/${prelude}): unbound draft must clear on auto-select`);
      assert.notEqual(
        env.document.activeElement,
        composeInput,
        `R11-H1 (${mode}/${prelude}): composer must blur on auto-select`,
      );

      // Releasing the pre-authority keybar gesture AND submitting the form must emit ZERO input!
      env.window.dispatchEvent(new FakeEvent("pointerup", {
        pointerId: 11,
        pointerType: "touch",
        clientX: 10,
        clientY: 10,
        bubbles: true,
        cancelable: true,
      }));
      composeForm.dispatchEvent(new FakeEvent("submit", { bubbles: true, cancelable: true }));
      const emittedInputs = env.decodedFrames(ws).filter(
        (f) => f.kind === BROWSER_PANE_INPUT ||
          (f.kind === BROWSER_AGENT_ACTION &&
           (f.json?.action === "injectPrompt" || f.json?.action === "sendInput")),
      );
      assert.equal(
        emittedInputs.length,
        0,
        `R11-H1 (${mode}/${prelude}): must emit ZERO writes for pre-authority text or keybar press`,
      );

      // Once destination IS established, normal keybar tap works AND drag-to-scroll still cancels!
      ws.sent.length = 0;
      enterBtn.dispatchEvent(new FakeEvent("pointerdown", {
        pointerId: 21,
        pointerType: "touch",
        isPrimary: true,
        clientX: 20,
        clientY: 20,
        bubbles: true,
        cancelable: true,
      }));
      env.window.dispatchEvent(new FakeEvent("pointermove", {
        pointerId: 21,
        pointerType: "touch",
        clientX: 50,
        clientY: 20,
      }));
      env.window.dispatchEvent(new FakeEvent("pointerup", {
        pointerId: 21,
        pointerType: "touch",
        clientX: 50,
        clientY: 20,
      }));
      assert.equal(
        env.decodedFrames(ws).filter(
          (f) => f.kind === BROWSER_PANE_INPUT ||
            (f.kind === BROWSER_AGENT_ACTION && f.json?.action === "sendInput"),
        ).length,
        0,
        `R11-H1 (${mode}/${prelude}): keybar drag-to-scroll must remain cancelled (cfa7741)`,
      );

      enterBtn.dispatchEvent(new FakeEvent("pointerdown", {
        pointerId: 22,
        pointerType: "touch",
        isPrimary: true,
        clientX: 20,
        clientY: 20,
        bubbles: true,
        cancelable: true,
      }));
      env.window.dispatchEvent(new FakeEvent("pointerup", {
        pointerId: 22,
        pointerType: "touch",
        clientX: 20,
        clientY: 20,
      }));
      assert.equal(
        env.decodedFrames(ws).filter(
          (f) => f.kind === BROWSER_PANE_INPUT ||
            (f.kind === BROWSER_AGENT_ACTION && f.json?.action === "sendInput"),
        ).length,
        1,
        `R11-H1 (${mode}/${prelude}): clean tap on bound destination must emit Enter`,
      );

      // Keybar press started on current destination must be cancelled if destination identity
      // changes before pointerup!
      ws.sent.length = 0;
      enterBtn.dispatchEvent(new FakeEvent("pointerdown", {
        pointerId: 23,
        pointerType: "touch",
        isPrimary: true,
        clientX: 20,
        clientY: 20,
        bubbles: true,
        cancelable: true,
      }));
      ws.simulateFrame(
        BRIDGE_PARENT_STATUS,
        JSON.stringify({
          type: "parent.status",
          trayKey: "anonymous:1",
          trayLabel: "tray 1",
          overlay: "none",
          paneView: { focusedPane: "1" },
          agentQueue: {
            sidePaneOpen: true,
            openDiscussionId: "",
            sessions: [
              {
                kind: "agent",
                id: "a2",
                provider: "codex",
                providerLabel: "Codex",
                trayKey: "anonymous:1",
                trayLabel: "tray 1",
                paneId: "1",
                state: "idle",
                stateLabel: "Idle",
              },
            ],
          },
          panes: [
            {
              trayKey: "anonymous:1",
              trayLabel: "tray 1",
              paneId: "1",
              busy: true,
              focused: true,
              activeTray: true,
              agentSessionId: "a2",
            },
          ],
        }),
      );
      env.window.dispatchEvent(new FakeEvent("pointerup", {
        pointerId: 23,
        pointerType: "touch",
        clientX: 20,
        clientY: 20,
      }));
      assert.equal(
        env.decodedFrames(ws).filter(
          (f) => f.kind === BROWSER_PANE_INPUT ||
            (f.kind === BROWSER_AGENT_ACTION && f.json?.action === "sendInput"),
        ).length,
        0,
        `R11-H1 (${mode}/${prelude}): keybar press across destination change must emit ZERO writes`,
      );
    } finally {
      env.cleanup();
    }
  };

  for (const mode of ["agent", "shell"]) {
    for (const prelude of ["none", "minimal", "empty"]) {
      await runMobileInitialBarrierCase({ mode, prelude });
    }
  }

  // ---------------------------------------------------------------------------
  // 2. Desktop R11-M1 (accepted nudge after external return to origin),
  //    R11-M2 (malformed partial-option & empty question/rec continuation),
  //    and R11-M4 (native HTML <textarea> CRLF/CR normalization preservation).
  // ---------------------------------------------------------------------------
  {
    const env = createBrowserEnv(BROWSER_HTML);
    try {
      vm.runInContext(BROWSER_CLIENT_JS, env.ctx);
      await new Promise((resolve) => setImmediate(resolve));
      const ws = env.sockets[0];
      assert.ok(ws);
      ws.simulateOpen();

      const queueListEl = env.document.getElementById("agent-queue-list");
      const bodyEl = env.document.getElementById("discussion-body");
      const nudgeInput = env.document.getElementById("discussion-nudge-input");
      const nudgeSendBtn = env.document.getElementById("discussion-nudge-send");
      const handoffPromptInput = env.document.getElementById("discussion-handoff-prompt");
      const handoffSubmitBtn = env.document.getElementById("discussion-handoff-submit");

      const d1Detail = makeDetail({ id: "d1", topic: "Topic D1", summaryRevision: 6 });
      const d2Detail = makeDetail({ id: "d2", topic: "Topic D2", summaryRevision: 2 });

      ws.simulateFrame(
        BRIDGE_PARENT_STATUS,
        JSON.stringify({
          type: "parent.status",
          trayKey: "anonymous:1",
          trayLabel: "tray 1",
          overlay: "none",
          paneView: { focusedPane: "1" },
          agentQueue: {
            sidePaneOpen: true,
            openDiscussionId: "",
            sessions: [
              { kind: "discussion", id: "d1", topic: "Topic D1", state: "needs_action", stateLabel: "Action", summaryRevision: 6 },
              { kind: "discussion", id: "d2", topic: "Topic D2", state: "needs_action", stateLabel: "Action", summaryRevision: 2 },
            ],
          },
        }),
      );
      const clickDesktopRow = (id) => {
        const row = queueListEl.querySelectorAll(".agent-queue-discussion").find((el) => el.dataset?.discussionId === id);
        assert.ok(row, `expected row ${id}`);
        row.click();
      };

      // R11-M1 (Desktop): submit "sent once" on d1 -> switch locally to d2 -> external return to
      // d1 -> receive ok ack -> explicit reselection of d1 MUST stay empty (no duplicate nudge)!
      clickDesktopRow("d1");
      ws.simulateFrame(BRIDGE_UI_EVENT, JSON.stringify({ event: "discussionDetail", discussion: d1Detail }));
      nudgeInput.value = "sent once";
      nudgeInput.dispatchEvent(new FakeEvent("input"));
      ws.sent.length = 0;
      nudgeSendBtn.click();
      const nudgeReq = env.decodedFrames(ws).find((f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "nudge");
      assert.ok(nudgeReq);
      clickDesktopRow("d2");
      ws.simulateFrame(BRIDGE_UI_EVENT, JSON.stringify({ event: "discussionDetail", discussion: d2Detail }));
      ws.simulateFrame(BRIDGE_UI_EVENT, JSON.stringify({ event: "openDiscussion", discussionId: "d1" }));
      ws.simulateFrame(BRIDGE_UI_EVENT, JSON.stringify({ event: "discussionDetail", discussion: d1Detail }));
      assert.equal(nudgeInput.value, "");
      ws.simulateFrame(
        BRIDGE_UI_EVENT,
        JSON.stringify({ event: "discussionNudgeResult", requestId: nudgeReq.json.requestId, discussionId: "d1", ok: true }),
      );
      clickDesktopRow("d1");
      assert.equal(nudgeInput.value, "", "R11-M1 desktop: already-accepted nudge must NOT be restored on reselection");

      // Control: genuinely newer edit on d1 before ack survives!
      nudgeInput.value = "first text";
      nudgeInput.dispatchEvent(new FakeEvent("input"));
      ws.sent.length = 0;
      nudgeSendBtn.click();
      const nudgeReq2 = env.decodedFrames(ws).find((f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "nudge");
      assert.ok(nudgeReq2);
      nudgeInput.value = "newer edit";
      nudgeInput.dispatchEvent(new FakeEvent("input"));
      ws.simulateFrame(
        BRIDGE_UI_EVENT,
        JSON.stringify({ event: "discussionNudgeResult", requestId: nudgeReq2.json.requestId, discussionId: "d1", ok: true }),
      );
      assert.equal(nudgeInput.value, "newer edit", "R11-M1 desktop: newer edit must survive ack");
      nudgeInput.value = "";
      nudgeInput.dispatchEvent(new FakeEvent("input"));

      // R11-M2 (Desktop): Partial option with omitted, zero, or equal optionTotalBytes AND empty
      // question/recommendation continuation MUST be rejected with refreshDetail (option disabled)!
      const truncDetail = makeDetail({
        id: "d1",
        summaryRevision: 9,
        batchedUserDecisions: [
          {
            id: "u",
            question: "Which?",
            options: ["KEEP..."],
            optionTokens: ["16e5579394b655af"],
            optionsElided: true,
            optionsTruncated: true,
            textTruncated: true,
          },
        ],
        totalBatchedUserDecisions: 1,
        decisionsTruncated: true,
      });
      for (const badTotal of [undefined, 0, 4]) {
        ws.simulateFrame(BRIDGE_UI_EVENT, JSON.stringify({ event: "discussionDetail", discussion: truncDetail }));
        ws.sent.length = 0;
        findButtonByText(bodyEl, "Load full decisions").click();
        const req = env.decodedFrames(ws).find((f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "loadDecisions");
        assert.ok(req);
        ws.sent.length = 0;
        const decPayload = {
          id: "u",
          question: "Which?",
          options: ["KEEP"],
          optionTokens: ["16e5579394b655af"],
          optionsTruncated: true,
          totalOptions: 1,
        };
        if (badTotal !== undefined) {
          decPayload.optionTotalBytes = badTotal;
        }
        ws.simulateFrame(
          BRIDGE_UI_EVENT,
          JSON.stringify({
            event: "discussionDecisionsPage",
            discussionId: "d1",
            requestId: req.json.requestId,
            summaryRevision: 9,
            fromIndex: 0,
            fromOptionIndex: 0,
            fromField: "",
            fromByteOffset: 0,
            totalDecisions: 1,
            nextIndex: 0,
            nextOptionIndex: 0,
            nextField: "option",
            nextByteOffset: 4,
            hasMore: true,
            decisions: [decPayload],
          }),
        );
        assert.ok(
          env.decodedFrames(ws).some((f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "refreshDetail"),
          `R11-M2 desktop (optionTotalBytes=${String(badTotal)}): malformed partial option must trigger refreshDetail`,
        );
        const keepBtn = findButtonByText(bodyEl, "KEEP");
        assert.ok(!keepBtn || keepBtn.disabled, `R11-M2 desktop (optionTotalBytes=${String(badTotal)}): partial option must stay disabled`);
      }

      // Empty question continuation with 0 total + complete option MUST be rejected!
      ws.simulateFrame(BRIDGE_UI_EVENT, JSON.stringify({ event: "discussionDetail", discussion: truncDetail }));
      ws.sent.length = 0;
      findButtonByText(bodyEl, "Load full decisions").click();
      const qReq1 = env.decodedFrames(ws).find((f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "loadDecisions");
      assert.ok(qReq1);
      ws.sent.length = 0;
      ws.simulateFrame(
        BRIDGE_UI_EVENT,
        JSON.stringify({
          event: "discussionDecisionsPage",
          discussionId: "d1",
          requestId: qReq1.json.requestId,
          summaryRevision: 9,
          fromIndex: 0,
          fromOptionIndex: 0,
          fromField: "",
          fromByteOffset: 0,
          totalDecisions: 1,
          nextIndex: 0,
          nextOptionIndex: 0,
          nextField: "question",
          nextByteOffset: 4,
          hasMore: true,
          decisions: [
            {
              id: "u",
              question: "Part",
              questionByteOffset: 0,
              questionTotalBytes: 12,
              textTruncated: true,
              options: [],
              optionsTruncated: true,
              totalOptions: 1,
            },
          ],
        }),
      );
      const loadMoreBtn = findButtonByText(bodyEl, "Load remaining decision text (question)");
      assert.ok(loadMoreBtn, "R11-M2 desktop: expected button to continue loading truncated question");
      ws.sent.length = 0;
      loadMoreBtn.click();
      const qReq2 = env.decodedFrames(ws).find((f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "loadDecisions");
      assert.ok(qReq2 && qReq2.json.fromField === "question" && qReq2.json.fromByteOffset === 4);
      ws.sent.length = 0;
      ws.simulateFrame(
        BRIDGE_UI_EVENT,
        JSON.stringify({
          event: "discussionDecisionsPage",
          discussionId: "d1",
          requestId: qReq2.json.requestId,
          summaryRevision: 9,
          fromIndex: 0,
          fromOptionIndex: 0,
          fromField: "question",
          fromByteOffset: 4,
          totalDecisions: 1,
          nextIndex: 1,
          nextOptionIndex: 0,
          nextField: "",
          nextByteOffset: 0,
          hasMore: false,
          decisions: [
            {
              id: "u",
              question: "",
              questionByteOffset: 4,
              questionTotalBytes: 0,
              textTruncated: false,
              options: ["KEEP"],
              optionTokens: ["16e5579394b655af"],
              optionsTruncated: false,
              totalOptions: 1,
            },
          ],
        }),
      );
      assert.ok(
        env.decodedFrames(ws).some((f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "refreshDetail"),
        "R11-M2 desktop: empty question continuation must trigger refreshDetail",
      );

      // R11-M4 (Desktop): Native HTML <textarea> CRLF/CR normalization must NOT corrupt an
      // unmodified 90,000-byte approved prompt on resubmit, while deliberate edits submit cleanly!
      installNativeTextareaNormalization(handoffPromptInput);
      const exactApproved = `HEADER\r\nCR_ONLY\r${"A".repeat(90000 - 16)}`;
      assert.equal(Buffer.byteLength(exactApproved, "utf8"), 90000);
      const approvedDetail = makeDetail({
        id: "d1",
        summaryRevision: 10,
        handoffSummaryRevision: 10,
        handoffEligible: true,
        approvedHandoffPrompt: "SHORT",
        approvedHandoffPromptTruncated: true,
      });
      ws.simulateFrame(BRIDGE_UI_EVENT, JSON.stringify({ event: "discussionDetail", discussion: approvedDetail }));
      ws.sent.length = 0;
      findButtonByText(env.document.getElementById("discussion-header-actions"), "Hand off").click();
      const hpReq = env.decodedFrames(ws).find((f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "loadHandoffPrompt");
      assert.ok(hpReq);
      ws.simulateFrame(
        BRIDGE_UI_EVENT,
        JSON.stringify({
          event: "discussionHandoffPromptPage",
          discussionId: "d1",
          requestId: hpReq.json.requestId,
          summaryRevision: 10,
          field: "approved",
          byteOffset: 0,
          totalBytes: 90000,
          chunk: exactApproved,
          hasMore: false,
          nextByteOffset: 90000,
        }),
      );
      // Native textarea API value normalized \r\n -> \n (89,999 bytes), yet unmodified submit
      // MUST emit the exact 90,000-byte approved prompt verbatim!
      assert.equal(Buffer.byteLength(handoffPromptInput.value, "utf8"), 89999);
      ws.sent.length = 0;
      handoffSubmitBtn.click();
      const hoExact = env.decodedFrames(ws).find((f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "handoff");
      assert.ok(hoExact);
      assert.equal(hoExact.json.prompt, exactApproved, "R11-M4 desktop: unmodified approved CRLF/CR prompt must submit verbatim");
      assert.equal(Buffer.byteLength(hoExact.json.prompt, "utf8"), 90000);

      // Deliberate edit submits edited textarea text!
      ws.simulateFrame(
        BRIDGE_UI_EVENT,
        JSON.stringify({ event: "discussionHandoffResult", requestId: hoExact.json.requestId, discussionId: "d1", ok: false, error: "retry" }),
      );
      handoffPromptInput.value = "USER EDITED PROMPT";
      handoffPromptInput.dispatchEvent(new FakeEvent("input"));
      ws.sent.length = 0;
      handoffSubmitBtn.click();
      const hoEdited = env.decodedFrames(ws).find((f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "handoff");
      assert.ok(hoEdited);
      assert.equal(hoEdited.json.prompt, "USER EDITED PROMPT", "R11-M4 desktop: edited prompt must submit user edit");
    } finally {
      env.cleanup();
    }
  }

  // ---------------------------------------------------------------------------
  // 3. Mobile R11-M1 (accepted nudge after external return), R11-M2 (malformed
  //    partial option + empty rec continuation), R11-M3 (status with a1 +
  //    unchanged conflicting openDiscussionId="d2" BEFORE handoffResult), and
  //    R11-M4 (native HTML <textarea> CRLF/CR normalization preservation).
  // ---------------------------------------------------------------------------
  {
    const env = createBrowserEnv(MOBILE_HTML);
    try {
      vm.runInContext(MOBILE_JS, env.ctx);
      await new Promise((resolve) => setImmediate(resolve));
      const ws = env.sockets[0];
      assert.ok(ws);
      ws.simulateOpen();

      const composeForm = env.document.getElementById("mobile-compose-form");
      const composeInput = env.document.getElementById("mobile-compose-input");
      const queueBtn = env.document.getElementById("mobile-queue-btn");
      const queueList = env.document.getElementById("mobile-queue-list");
      const discBody = env.document.getElementById("mobile-discussion-body");
      const mHandoffPrompt = env.document.getElementById("mobile-handoff-prompt");
      const mHandoffSubmit = env.document.getElementById("mobile-handoff-submit-btn");

      const statusPayload = (openDiscId, extraSessions = [], extraPanes = []) => JSON.stringify({
        type: "parent.status",
        trayKey: "anonymous:1",
        trayLabel: "tray 1",
        overlay: "none",
        paneView: { focusedPane: "1" },
        agentQueue: {
          sidePaneOpen: true,
          openDiscussionId: openDiscId,
          sessions: [
            { kind: "discussion", id: "d1", topic: "Topic D1", state: "needs_action", stateLabel: "Action", summaryRevision: 6 },
            { kind: "discussion", id: "d2", topic: "Topic D2", state: "needs_action", stateLabel: "Action", summaryRevision: 2 },
            ...extraSessions,
          ],
        },
        panes: [
          { trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "1", busy: false, focused: true, activeTray: true },
          ...extraPanes,
        ],
      });
      const openMobileRow = (topicText) => {
        selectMobileQueueItem(env, topicText, "mobile-tab-agents");
      };

      const d1Detail = makeDetail({ id: "d1", topic: "Topic D1", summaryRevision: 6 });
      const d2Detail = makeDetail({ id: "d2", topic: "Topic D2", summaryRevision: 2 });

      ws.simulateFrame(BRIDGE_PARENT_STATUS, statusPayload("d2"));

      // R11-M1 (Mobile): submit "sent once" on d1 -> switch locally to d2 -> external return to
      // d1 -> ok ack -> explicit reselection of d1 MUST stay empty!
      openMobileRow("Topic D1");
      ws.simulateFrame(BRIDGE_UI_EVENT, JSON.stringify({ event: "discussionDetail", discussion: d1Detail }));
      composeInput.value = "sent once";
      composeInput.dispatchEvent(new FakeEvent("input"));
      ws.sent.length = 0;
      composeForm.dispatchEvent(new FakeEvent("submit", { bubbles: true, cancelable: true }));
      const mNudgeReq = env.decodedFrames(ws).find((f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "nudge");
      assert.ok(mNudgeReq);
      openMobileRow("Topic D2");
      ws.simulateFrame(BRIDGE_UI_EVENT, JSON.stringify({ event: "discussionDetail", discussion: d2Detail }));
      ws.simulateFrame(BRIDGE_UI_EVENT, JSON.stringify({ event: "openDiscussion", discussionId: "d1" }));
      ws.simulateFrame(BRIDGE_UI_EVENT, JSON.stringify({ event: "discussionDetail", discussion: d1Detail }));
      assert.equal(composeInput.value, "");
      ws.simulateFrame(
        BRIDGE_UI_EVENT,
        JSON.stringify({ event: "discussionNudgeResult", requestId: mNudgeReq.json.requestId, discussionId: "d1", ok: true }),
      );
      openMobileRow("Topic D1");
      assert.equal(composeInput.value, "", "R11-M1 mobile: already-accepted nudge must NOT be restored on reselection");

      // R11-M3 (Mobile): Client displays d1 while authoritative openDiscussionId is ALREADY "d2".
      // Status containing new implementer session a1 + unchanged "d2" arrives BEFORE
      // discussionHandoffResult(ok=true, sessionId="a1") -> MUST NOT redirect to a1!
      ws.simulateFrame(BRIDGE_UI_EVENT, JSON.stringify({ event: "discussionDetail", discussion: d1Detail }));
      findButtonByText(env.document.getElementById("mobile-discussion-bar"), "Hand off").click();
      ws.sent.length = 0;
      mHandoffSubmit.click();
      const mHoReq = env.decodedFrames(ws).find((f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "handoff");
      assert.ok(mHoReq);
      // Status containing a1 + unchanged conflicting openDiscussionId="d2" arrives FIRST!
      ws.simulateFrame(
        BRIDGE_PARENT_STATUS,
        statusPayload(
          "d2",
          [{ kind: "agent", id: "a1", provider: "codex", providerLabel: "Codex", trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "2", state: "working", stateLabel: "Working" }],
          [{ trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "2", busy: true, focused: true, activeTray: true, agentSessionId: "a1" }],
        ),
      );
      // Now immediate discussionHandoffResult arrives while a1 is already present!
      ws.simulateFrame(
        BRIDGE_UI_EVENT,
        JSON.stringify({
          event: "discussionHandoffResult",
          requestId: mHoReq.json.requestId,
          discussionId: "d1",
          ok: true,
          sessionId: "a1",
        }),
      );
      assert.equal(
        env.document.getElementById("mobile-discussion-view").hidden,
        false,
        "R11-M3 mobile: immediate handoff result under conflicting authority 'd2' must NOT redirect to a1",
      );
      ws.sent.length = 0;
      composeInput.value = "";
      composeForm.dispatchEvent(new FakeEvent("submit", { bubbles: true, cancelable: true }));
      assert.equal(
        env.decodedFrames(ws).filter(
          (f) => f.kind === BROWSER_PANE_INPUT ||
            (f.kind === BROWSER_AGENT_ACTION && f.json?.action === "sendInput"),
        ).length,
        0,
        "R11-M3 mobile: pressing Send must emit ZERO input to a1",
      );

      // R11-M2 (Mobile): Malformed partial option (omitted/0/equal total) + empty recommendation
      // continuation MUST trigger refreshDetail and keep option disabled!
      const mTruncDetail = makeDetail({
        id: "d1",
        summaryRevision: 9,
        batchedUserDecisions: [
          {
            id: "u",
            question: "Which?",
            options: ["KEEP..."],
            optionTokens: ["16e5579394b655af"],
            optionsElided: true,
            optionsTruncated: true,
            textTruncated: true,
          },
        ],
        totalBatchedUserDecisions: 1,
        decisionsTruncated: true,
      });
      for (const badTotal of [undefined, 0, 4]) {
        ws.simulateFrame(BRIDGE_UI_EVENT, JSON.stringify({ event: "discussionDetail", discussion: mTruncDetail }));
        ws.sent.length = 0;
        findButtonByText(discBody, "Load full decisions").click();
        const req = env.decodedFrames(ws).find((f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "loadDecisions");
        assert.ok(req);
        ws.sent.length = 0;
        const decPayload = {
          id: "u",
          question: "Which?",
          options: ["KEEP"],
          optionTokens: ["16e5579394b655af"],
          optionsTruncated: true,
          totalOptions: 1,
        };
        if (badTotal !== undefined) {
          decPayload.optionTotalBytes = badTotal;
        }
        ws.simulateFrame(
          BRIDGE_UI_EVENT,
          JSON.stringify({
            event: "discussionDecisionsPage",
            discussionId: "d1",
            requestId: req.json.requestId,
            summaryRevision: 9,
            fromIndex: 0,
            fromOptionIndex: 0,
            fromField: "",
            fromByteOffset: 0,
            totalDecisions: 1,
            nextIndex: 0,
            nextOptionIndex: 0,
            nextField: "option",
            nextByteOffset: 4,
            hasMore: true,
            decisions: [decPayload],
          }),
        );
        assert.ok(
          env.decodedFrames(ws).some((f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "refreshDetail"),
          `R11-M2 mobile (optionTotalBytes=${String(badTotal)}): malformed partial option must trigger refreshDetail`,
        );
        const keepBtn = findButtonByText(discBody, "KEEP");
        assert.ok(!keepBtn || keepBtn.disabled, `R11-M2 mobile (optionTotalBytes=${String(badTotal)}): partial option must stay disabled`);
      }

      // Empty recommendation continuation with 0 total + complete option MUST be rejected on Mobile!
      ws.simulateFrame(BRIDGE_UI_EVENT, JSON.stringify({ event: "discussionDetail", discussion: mTruncDetail }));
      ws.sent.length = 0;
      findButtonByText(discBody, "Load full decisions").click();
      const mRecReq1 = env.decodedFrames(ws).find((f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "loadDecisions");
      assert.ok(mRecReq1);
      ws.simulateFrame(
        BRIDGE_UI_EVENT,
        JSON.stringify({
          event: "discussionDecisionsPage",
          discussionId: "d1",
          requestId: mRecReq1.json.requestId,
          summaryRevision: 9,
          fromIndex: 0,
          fromOptionIndex: 0,
          fromField: "",
          fromByteOffset: 0,
          totalDecisions: 1,
          nextIndex: 0,
          nextOptionIndex: 0,
          nextField: "recommendation",
          nextByteOffset: 4,
          hasMore: true,
          decisions: [
            {
              id: "u",
              question: "Which?",
              recommendation: "Rec1",
              recommendationByteOffset: 0,
              recommendationTotalBytes: 12,
              textTruncated: true,
              options: [],
              optionsTruncated: true,
              totalOptions: 1,
            },
          ],
        }),
      );
      const mLoadMoreBtn = findButtonByText(discBody, "Load remaining decision text (recommendation)");
      assert.ok(mLoadMoreBtn, "R11-M2 mobile: expected button to continue loading truncated recommendation");
      ws.sent.length = 0;
      mLoadMoreBtn.click();
      const mRecReq2 = env.decodedFrames(ws).find((f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "loadDecisions");
      assert.ok(mRecReq2 && mRecReq2.json.fromField === "recommendation" && mRecReq2.json.fromByteOffset === 4);
      ws.sent.length = 0;
      ws.simulateFrame(
        BRIDGE_UI_EVENT,
        JSON.stringify({
          event: "discussionDecisionsPage",
          discussionId: "d1",
          requestId: mRecReq2.json.requestId,
          summaryRevision: 9,
          fromIndex: 0,
          fromOptionIndex: 0,
          fromField: "recommendation",
          fromByteOffset: 4,
          totalDecisions: 1,
          nextIndex: 1,
          nextOptionIndex: 0,
          nextField: "",
          nextByteOffset: 0,
          hasMore: false,
          decisions: [
            {
              id: "u",
              question: "Which?",
              recommendation: "",
              recommendationByteOffset: 4,
              recommendationTotalBytes: 0,
              textTruncated: false,
              options: ["KEEP"],
              optionTokens: ["16e5579394b655af"],
              optionsTruncated: false,
              totalOptions: 1,
            },
          ],
        }),
      );
      assert.ok(
        env.decodedFrames(ws).some((f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "refreshDetail"),
        "R11-M2 mobile: empty recommendation continuation must trigger refreshDetail",
      );

      // R11-M4 (Mobile): Native HTML <textarea> CRLF/CR normalization preserves exact 90,000-byte
      // approved prompt while unmodified, and sends deliberate edits!
      installNativeTextareaNormalization(mHandoffPrompt);
      const mExactApproved = `MOBILE\r\nCR_LINE\r${"B".repeat(90000 - 16)}`;
      assert.equal(Buffer.byteLength(mExactApproved, "utf8"), 90000);
      const mApprovedDetail = makeDetail({
        id: "d1",
        summaryRevision: 10,
        handoffSummaryRevision: 10,
        handoffEligible: true,
        approvedHandoffPrompt: "SHORT",
        approvedHandoffPromptTruncated: true,
      });
      ws.simulateFrame(BRIDGE_UI_EVENT, JSON.stringify({ event: "discussionDetail", discussion: mApprovedDetail }));
      ws.sent.length = 0;
      findButtonByText(env.document.getElementById("mobile-discussion-bar"), "Hand off").click();
      const mHpReq = env.decodedFrames(ws).find((f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "loadHandoffPrompt");
      assert.ok(mHpReq);
      ws.simulateFrame(
        BRIDGE_UI_EVENT,
        JSON.stringify({
          event: "discussionHandoffPromptPage",
          discussionId: "d1",
          requestId: mHpReq.json.requestId,
          summaryRevision: 10,
          field: "approved",
          byteOffset: 0,
          totalBytes: 90000,
          chunk: mExactApproved,
          hasMore: false,
          nextByteOffset: 90000,
        }),
      );
      assert.equal(Buffer.byteLength(mHandoffPrompt.value, "utf8"), 89999);
      ws.sent.length = 0;
      mHandoffSubmit.click();
      const mHoExact = env.decodedFrames(ws).find((f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "handoff");
      assert.ok(mHoExact);
      assert.equal(mHoExact.json.prompt, mExactApproved, "R11-M4 mobile: unmodified approved CRLF/CR prompt must submit verbatim");
      assert.equal(Buffer.byteLength(mHoExact.json.prompt, "utf8"), 90000);

      ws.simulateFrame(
        BRIDGE_UI_EVENT,
        JSON.stringify({ event: "discussionHandoffResult", requestId: mHoExact.json.requestId, discussionId: "d1", ok: false, error: "retry" }),
      );
      mHandoffPrompt.value = "MOBILE EDITED";
      mHandoffPrompt.dispatchEvent(new FakeEvent("input"));
      ws.sent.length = 0;
      mHandoffSubmit.click();
      const mHoEdited = env.decodedFrames(ws).find((f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "handoff");
      assert.ok(mHoEdited);
      assert.equal(mHoEdited.json.prompt, "MOBILE EDITED", "R11-M4 mobile: edited prompt must submit user edit");
    } finally {
      env.cleanup();
    }
  }
}

async function testDesktopAndMobileRound12Hardening() {
  const BROWSER_AGENT_ACTION = "B";
  const findAll = (root, pred) => {
    const out = [];
    const visit = (node) => {
      if (!node) {
        return;
      }
      if (pred(node)) {
        out.push(node);
      }
      for (const child of (node.children || [])) {
        visit(child);
      }
    };
    visit(root);
    return out;
  };
  const scenarios = [
    "oversized_all",
    "header_then_option",
    "question_then_rec_then_option",
    "question_then_option_no_rec",
  ];

  // ---------------------------------------------------------------------------
  // 1. R12-H1 End-to-end REAL C++ serializer -> compiled Desktop & Mobile
  //    decision pagination across ALL zero-offset field transitions + oversized
  //    UTF-8 fields! (Exercises real protobuf JSON output from C++ directly!)
  // ---------------------------------------------------------------------------
  if (wireDumper) {
    for (const scenario of scenarios) {
      const meta = dumpWireJson(["meta", scenario]);
      const realDetailEvent = dumpWireJson(["detail", scenario]);
      assert.equal(realDetailEvent.event, "discussionDetail");

      // 1A. Compiled Desktop client driven end-to-end by real C++ serializer
      {
        const env = createBrowserEnv(BROWSER_HTML);
        try {
          vm.runInContext(BROWSER_DISCUSSION_JS, env.ctx);
          vm.runInContext(BROWSER_CLIENT_JS, env.ctx);
          await new Promise((resolve) => setImmediate(resolve));
          const ws = env.sockets[0];
          ws.simulateOpen();
          ws.simulateFrame(
            BRIDGE_PARENT_STATUS,
            JSON.stringify({
              type: "parent.status",
              trayKey: "anonymous:1",
              trayLabel: "tray 1",
              overlay: "none",
              paneView: { focusedPane: "1" },
              agentQueue: {
                sidePaneOpen: true,
                openDiscussionId: meta.discussionId,
                sessions: [
                  {
                    kind: "discussion",
                    id: meta.discussionId,
                    topic: "E2E wire pagination",
                    state: "needs_action",
                    stateLabel: "Action",
                    summaryRevision: meta.summaryRevision,
                  },
                ],
              },
              panes: [{ trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "1", busy: false, focused: true, activeTray: true }],
            }),
          );
          ws.simulateFrame(BRIDGE_UI_EVENT, JSON.stringify(realDetailEvent));
          const bodyEl = env.document.getElementById("discussion-body");
          let pagesFetched = 0;
          let sawZeroOffsetTransition = false;
          while (pagesFetched < 25) {
            const loadBtn = findAll(bodyEl, (el) => el.tagName === "BUTTON").find(
              (b) => /^Load (full|more|remaining)/.test(b.textContent || ""),
            );
            if (!loadBtn) {
              break;
            }
            ws.sent.length = 0;
            loadBtn.click();
            const reqFrame = env.decodedFrames(ws).find(
              (f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "loadDecisions",
            );
            assert.ok(reqFrame, `R12-H1 desktop (${scenario}): expected loadDecisions request`);
            const req = reqFrame.json;
            const pageEvt = dumpWireJson([
              "page",
              scenario,
              String(req.requestId || ""),
              String(req.fromIndex ?? 0),
              String(req.fromOptionIndex ?? 0),
              String(req.fromField ?? ""),
              String(req.fromByteOffset ?? 0),
              String(req.summaryRevision ?? 0),
            ]);
            if (pageEvt.nextField && Number(pageEvt.nextByteOffset || 0) === 0) {
              sawZeroOffsetTransition = true;
            }
            ws.sent.length = 0;
            ws.simulateFrame(BRIDGE_UI_EVENT, JSON.stringify(pageEvt));
            const unexpectedRefresh = env.decodedFrames(ws).find(
              (f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "refreshDetail",
            );
            assert.equal(
              unexpectedRefresh,
              undefined,
              `R12-H1 desktop (${scenario}): valid C++ page ${pagesFetched} must NOT trigger refreshDetail`,
            );
            ++pagesFetched;
          }
          assert.ok(pagesFetched > 0, `R12-H1 desktop (${scenario}): expected at least 1 page`);
          assert.ok(
            sawZeroOffsetTransition,
            `R12-H1 desktop (${scenario}): scenario must exercise real C++ zero-offset field transition`,
          );
          const qSpan = findAll(bodyEl, (el) => el.classList.contains("disc-decision-q"))[0];
          assert.equal(qSpan?.textContent, meta.question, `R12-H1 desktop (${scenario}): exact question match`);
          if (meta.recommendation) {
            const recDiv = findAll(bodyEl, (el) => el.classList.contains("disc-muted")).find(
              (el) => (el.textContent || "").startsWith("Recommended: "),
            );
            assert.equal(
              recDiv?.textContent,
              `Recommended: ${meta.recommendation}`,
              `R12-H1 desktop (${scenario}): exact recommendation match`,
            );
          }
          const optBtns = findAll(bodyEl, (el) => el.classList.contains("disc-option-pill")).filter(
            (b) => b.textContent !== "Answer in nudge" && b.textContent !== "Marked answered",
          );
          assert.equal(optBtns.length, meta.options.length);
          for (let i = 0; i < meta.options.length; ++i) {
            assert.equal(optBtns[i].disabled, false, `R12-H1 desktop (${scenario}): option ${i} enabled`);
            assert.equal(optBtns[i].textContent, meta.options[i], `R12-H1 desktop (${scenario}): option ${i} exact text`);
          }
          // Clicking option 0 and sending nudge MUST emit the exact C++ SHA-256 optionToken!
          optBtns[0].click();
          ws.sent.length = 0;
          env.document.getElementById("discussion-nudge-send").click();
          const nudge = env.decodedFrames(ws).find(
            (f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "nudge",
          );
          assert.ok(nudge, `R12-H1 desktop (${scenario}): expected nudge submission`);
          assert.deepEqual(nudge.json.selectedOptions, [
            { decisionId: meta.decisionId, optionIndex: 0, optionToken: meta.optionTokens[0] },
          ]);
        } finally {
          env.cleanup();
        }
      }

      // 1B. Compiled Mobile client driven end-to-end by real C++ serializer
      {
        const env = createBrowserEnv(MOBILE_HTML);
        try {
          vm.runInContext(MOBILE_JS, env.ctx);
          await new Promise((resolve) => setImmediate(resolve));
          const ws = env.sockets[0];
          ws.simulateOpen();
          ws.simulateFrame(
            BRIDGE_PARENT_STATUS,
            JSON.stringify({
              type: "parent.status",
              trayKey: "anonymous:1",
              trayLabel: "tray 1",
              overlay: "none",
              paneView: { focusedPane: "1" },
              agentQueue: {
                sidePaneOpen: true,
                openDiscussionId: meta.discussionId,
                sessions: [
                  {
                    kind: "discussion",
                    id: meta.discussionId,
                    topic: "E2E wire pagination",
                    state: "needs_action",
                    stateLabel: "Action",
                    summaryRevision: meta.summaryRevision,
                  },
                ],
              },
              panes: [{ trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "1", busy: false, focused: true, activeTray: true }],
            }),
          );
          ws.simulateFrame(BRIDGE_UI_EVENT, JSON.stringify(realDetailEvent));
          const discBody = env.document.getElementById("mobile-discussion-body");
          let pagesFetched = 0;
          let sawZeroOffsetTransition = false;
          while (pagesFetched < 25) {
            const loadBtn = findAll(discBody, (el) => el.tagName === "BUTTON").find(
              (b) => /^Load (full|more|remaining)/.test(b.textContent || ""),
            );
            if (!loadBtn) {
              break;
            }
            ws.sent.length = 0;
            loadBtn.click();
            const reqFrame = env.decodedFrames(ws).find(
              (f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "loadDecisions",
            );
            assert.ok(reqFrame, `R12-H1 mobile (${scenario}): expected loadDecisions request`);
            const req = reqFrame.json;
            const pageEvt = dumpWireJson([
              "page",
              scenario,
              String(req.requestId || ""),
              String(req.fromIndex ?? 0),
              String(req.fromOptionIndex ?? 0),
              String(req.fromField ?? ""),
              String(req.fromByteOffset ?? 0),
              String(req.summaryRevision ?? 0),
            ]);
            if (pageEvt.nextField && Number(pageEvt.nextByteOffset || 0) === 0) {
              sawZeroOffsetTransition = true;
            }
            ws.sent.length = 0;
            ws.simulateFrame(BRIDGE_UI_EVENT, JSON.stringify(pageEvt));
            const unexpectedRefresh = env.decodedFrames(ws).find(
              (f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "refreshDetail",
            );
            assert.equal(
              unexpectedRefresh,
              undefined,
              `R12-H1 mobile (${scenario}): valid C++ page ${pagesFetched} must NOT trigger refreshDetail`,
            );
            ++pagesFetched;
          }
          assert.ok(pagesFetched > 0, `R12-H1 mobile (${scenario}): expected at least 1 page`);
          assert.ok(sawZeroOffsetTransition);
          const qEl = findAll(discBody, (el) => el.classList.contains("queue-card-meta")).find(
            (el) => (el.textContent || "").startsWith(`${meta.decisionId}: `),
          );
          assert.equal(
            qEl?.textContent,
            `${meta.decisionId}: ${meta.question}`,
            `R12-H1 mobile (${scenario}): exact question match`,
          );
          if (meta.recommendation) {
            const recEl = findAll(discBody, (el) => el.classList.contains("queue-card-sub")).find(
              (el) => (el.textContent || "").startsWith("Recommended: "),
            );
            assert.equal(
              recEl?.textContent,
              `Recommended: ${meta.recommendation}`,
              `R12-H1 mobile (${scenario}): exact recommendation match`,
            );
          }
          const optBtns = findAll(discBody, (el) => el.classList.contains("m-disc-opt-btn")).filter(
            (b) => b.textContent !== "Answer in nudge" && b.textContent !== "Marked answered",
          );
          assert.equal(optBtns.length, meta.options.length);
          for (let i = 0; i < meta.options.length; ++i) {
            assert.equal(optBtns[i].disabled, false, `R12-H1 mobile (${scenario}): option ${i} enabled`);
            assert.equal(optBtns[i].textContent, meta.options[i], `R12-H1 mobile (${scenario}): option ${i} exact text`);
          }
          optBtns[0].click();
          ws.sent.length = 0;
          env.document.getElementById("mobile-compose-form").dispatchEvent(
            new FakeEvent("submit", { bubbles: true, cancelable: true }),
          );
          const nudge = env.decodedFrames(ws).find(
            (f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "nudge",
          );
          assert.ok(nudge, `R12-H1 mobile (${scenario}): expected nudge submission`);
          assert.deepEqual(nudge.json.selectedOptions, [
            { decisionId: meta.decisionId, optionIndex: 0, optionToken: meta.optionTokens[0] },
          ]);
        } finally {
          env.cleanup();
        }
      }
    }
  }

  // ---------------------------------------------------------------------------
  // 2. R12-M1 Contradictory cursor matrix + R12-M2 compacted activeWorkspacePath
  //    on BOTH Desktop and Mobile!
  // ---------------------------------------------------------------------------
  const r12StatusWithCompactedWorkspace = (workspacePath, isGit = true) => JSON.stringify({
    type: "parent.status",
    trayKey: "anonymous:1",
    trayLabel: "tray 1",
    overlay: "none",
    paneView: { focusedPane: "1" },
    agentQueue: {
      sidePaneOpen: true,
      openDiscussionId: "d1",
      ...(workspacePath !== undefined ? { activeWorkspacePath: workspacePath } : {}),
      activeWorkspaceIsGit: isGit,
      sessions: [
        { kind: "discussion", id: "d1", topic: "Topic D1", state: "needs_action", stateLabel: "Action", summaryRevision: 4 },
      ],
    },
    panes: [{ trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "1", busy: false, focused: true, activeTray: true }],
  });

  const compactedDetailForR12M1 = makeDetail({
    id: "d1",
    summaryRevision: 4,
    decisionsTruncated: true,
    totalBatchedUserDecisions: 1,
    batchedUserDecisions: [
      { id: "u", question: "Which?", options: [], optionsElided: true, optionsTruncated: true, totalOptions: 2 },
    ],
  });

  // 2A. Desktop R12-M1 + R12-M2
  {
    const env = createBrowserEnv(BROWSER_HTML);
    try {
      vm.runInContext(BROWSER_DISCUSSION_JS, env.ctx);
      vm.runInContext(BROWSER_CLIENT_JS, env.ctx);
      await new Promise((resolve) => setImmediate(resolve));
      const ws = env.sockets[0];
      ws.simulateOpen();
      ws.simulateFrame(
        BRIDGE_PARENT_STATUS,
        r12StatusWithCompactedWorkspace("/tmp/abbreviated/path/truncated/by/pass4..."),
      );
      ws.simulateFrame(BRIDGE_UI_EVENT, JSON.stringify({ event: "discussionDetail", discussion: compactedDetailForR12M1 }));
      const bodyEl = env.document.getElementById("discussion-body");

      // Exact Astra R12-M1 contradictory nextIndex=1 cursor with nextField="option", nextByteOffset=4
      // MUST be rejected BEFORE enabling "KEEP"!
      ws.sent.length = 0;
      findButtonByText(bodyEl, "Load full decisions").click();
      const req = env.decodedFrames(ws).find((f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "loadDecisions");
      assert.ok(req);
      ws.sent.length = 0;
      ws.simulateFrame(
        BRIDGE_UI_EVENT,
        JSON.stringify({
          event: "discussionDecisionsPage",
          discussionId: "d1",
          requestId: req.json.requestId,
          summaryRevision: 4,
          fromIndex: 0,
          nextIndex: 1,
          nextOptionIndex: 0,
          nextField: "option",
          nextByteOffset: 4,
          totalDecisions: 1,
          hasMore: true,
          decisions: [
            {
              id: "u",
              question: "Which?",
              options: ["KEEP"],
              optionTokens: ["16e5579394b655af"],
              optionsTruncated: true,
              totalOptions: 2,
            },
          ],
        }),
      );
      assert.ok(
        env.decodedFrames(ws).some((f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "refreshDetail"),
        "R12-M1 desktop: contradictory nextIndex cursor must reject and emit refreshDetail",
      );
      const keepBtn = findAll(bodyEl, (el) => el.classList.contains("disc-option-pill")).find(
        (b) => (b.textContent || "").includes("KEEP"),
      );
      assert.ok(!keepBtn || keepBtn.disabled, "R12-M1 desktop: KEEP must NOT be enabled");

      // Illegal zero-offset nextField="question" MUST also be rejected!
      ws.simulateFrame(BRIDGE_UI_EVENT, JSON.stringify({ event: "discussionDetail", discussion: compactedDetailForR12M1 }));
      ws.sent.length = 0;
      findButtonByText(bodyEl, "Load full decisions").click();
      const req2 = env.decodedFrames(ws).find((f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "loadDecisions");
      assert.ok(req2);
      ws.sent.length = 0;
      ws.simulateFrame(
        BRIDGE_UI_EVENT,
        JSON.stringify({
          event: "discussionDecisionsPage",
          discussionId: "d1",
          requestId: req2.json.requestId,
          summaryRevision: 4,
          fromIndex: 0,
          nextIndex: 0,
          nextOptionIndex: 0,
          nextField: "question",
          nextByteOffset: 0,
          totalDecisions: 1,
          hasMore: true,
          decisions: [{ id: "u", question: "Partial", options: [], textTruncated: true, optionsTruncated: true, totalOptions: 1 }],
        }),
      );
      assert.ok(
        env.decodedFrames(ws).some((f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "refreshDetail"),
        "R12-H1 desktop: illegal zero-offset question cursor must be rejected",
      );

      // R12-M2 (Desktop): Abbreviated "..." workspacePath MUST NOT prepopulate or claim detected Git repo!
      const createDialog = env.document.getElementById("discussion-create-dialog");
      const createTopicInput = env.document.getElementById("discussion-create-topic");
      const createWorkspaceInput = env.document.getElementById("discussion-create-workspace");
      const createWorkspaceHint = env.document.getElementById("discussion-create-workspace-hint");
      const createSubmitBtn = env.document.getElementById("discussion-create-submit");
      env.document.getElementById("agent-launch-discussion").click();
      assert.equal(createDialog.open, true);
      assert.equal(createWorkspaceInput.value, "", "R12-M2 desktop: abbreviated '...' workspace must not prepopulate input");
      assert.ok(
        !(createWorkspaceHint.textContent || "").includes("Detected Git repository"),
        "R12-M2 desktop: abbreviated workspace must not claim Detected Git repository",
      );
      createTopicInput.value = "Use authoritative tray workspace";
      ws.sent.length = 0;
      createSubmitBtn.click();
      const createAction = env.decodedFrames(ws).find((f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "create");
      assert.ok(createAction);
      assert.equal(createAction.json.workspacePath, "", "R12-M2 desktop: submitting unmodified dialog must send empty workspacePath");

      // Valid verbatim workspacePath still prepopulates and shows Detected Git repository!
      ws.simulateFrame(BRIDGE_PARENT_STATUS, r12StatusWithCompactedWorkspace("/tmp/exact-valid-repo", true));
      env.document.getElementById("agent-launch-discussion").click();
      assert.equal(createWorkspaceInput.value, "/tmp/exact-valid-repo");
      assert.ok((createWorkspaceHint.textContent || "").includes("Detected Git repository"));
    } finally {
      env.cleanup();
    }
  }

  // 2B. Mobile R12-M1 + R12-M2
  {
    const env = createBrowserEnv(MOBILE_HTML);
    try {
      vm.runInContext(MOBILE_JS, env.ctx);
      await new Promise((resolve) => setImmediate(resolve));
      const ws = env.sockets[0];
      ws.simulateOpen();
      ws.simulateFrame(
        BRIDGE_PARENT_STATUS,
        r12StatusWithCompactedWorkspace("/tmp/abbreviated/path/truncated/by/pass4..."),
      );
      ws.simulateFrame(BRIDGE_UI_EVENT, JSON.stringify({ event: "discussionDetail", discussion: compactedDetailForR12M1 }));
      const discBody = env.document.getElementById("mobile-discussion-body");

      ws.sent.length = 0;
      findButtonByText(discBody, "Load full decisions").click();
      const req = env.decodedFrames(ws).find((f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "loadDecisions");
      assert.ok(req);
      ws.sent.length = 0;
      ws.simulateFrame(
        BRIDGE_UI_EVENT,
        JSON.stringify({
          event: "discussionDecisionsPage",
          discussionId: "d1",
          requestId: req.json.requestId,
          summaryRevision: 4,
          fromIndex: 0,
          nextIndex: 1,
          nextOptionIndex: 0,
          nextField: "option",
          nextByteOffset: 4,
          totalDecisions: 1,
          hasMore: true,
          decisions: [
            {
              id: "u",
              question: "Which?",
              options: ["KEEP"],
              optionTokens: ["16e5579394b655af"],
              optionsTruncated: true,
              totalOptions: 2,
            },
          ],
        }),
      );
      assert.ok(
        env.decodedFrames(ws).some((f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "refreshDetail"),
        "R12-M1 mobile: contradictory nextIndex cursor must reject and emit refreshDetail",
      );
      const keepBtn = findAll(discBody, (el) => el.classList.contains("m-disc-opt-btn")).find(
        (b) => (b.textContent || "").includes("KEEP"),
      );
      assert.ok(!keepBtn || keepBtn.disabled, "R12-M1 mobile: KEEP must NOT be enabled");

      // R12-M2 (Mobile): Abbreviated "..." workspacePath MUST NOT prepopulate or claim Detected Git repo!
      env.document.getElementById("mobile-new-btn").click();
      const discProviderBtn = findAll(
        env.document.getElementById("mobile-provider-picker"),
        (el) => el.tagName === "BUTTON",
      ).find((b) => b.dataset.provider === "discussion");
      assert.ok(discProviderBtn);
      discProviderBtn.click();
      const mWsInput = env.document.getElementById("mobile-discussion-workspace");
      const mWsHint = env.document.getElementById("mobile-discussion-workspace-hint");
      const mTopicInput = env.document.getElementById("mobile-initial-prompt");
      const mLaunchBtn = env.document.getElementById("mobile-launch-btn");
      assert.equal(mWsInput.value, "", "R12-M2 mobile: abbreviated '...' workspace must not prepopulate");
      assert.ok(
        !(mWsHint.textContent || "").includes("Detected Git repository"),
        "R12-M2 mobile: abbreviated workspace must not claim Detected Git repository",
      );
      mTopicInput.value = "Mobile authoritative workspace";
      ws.sent.length = 0;
      mLaunchBtn.click();
      const mCreate = env.decodedFrames(ws).find((f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "create");
      assert.ok(mCreate);
      assert.equal(mCreate.json.workspacePath, "");
    } finally {
      env.cleanup();
    }
  }

  // ---------------------------------------------------------------------------
  // 3. R12-H2A: Delayed ?session=a1 deep link AND delayed service-worker
  //    openSession MUST cancel on intervening explicit local navigation and
  //    MUST blur/clear composer when resolving automatically!
  // ---------------------------------------------------------------------------
  {
    const fakeSw = new FakeEventTarget();
    fakeSw.register = async () => ({ pushManager: { getSubscription: async () => null } });
    const env = createBrowserEnv(MOBILE_HTML, { search: "?session=a1", serviceWorker: fakeSw });
    try {
      vm.runInContext(MOBILE_JS, env.ctx);
      await new Promise((resolve) => setImmediate(resolve));
      const ws = env.sockets[0];
      ws.simulateOpen();
      const composeInput = env.document.getElementById("mobile-compose-input");
      const composeForm = env.document.getElementById("mobile-compose-form");

      const statusWithoutA1 = JSON.stringify({
        type: "parent.status",
        trayKey: "anonymous:1",
        trayLabel: "tray 1",
        overlay: "none",
        paneView: { focusedPane: "1" },
        agentQueue: {
          sidePaneOpen: true,
          openDiscussionId: "",
          sessions: [
            { kind: "discussion", id: "d2", topic: "Topic D2", state: "needs_action", stateLabel: "Action", summaryRevision: 2 },
          ],
        },
        panes: [{ trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "1", busy: false, focused: true, activeTray: true }],
      });
      ws.simulateFrame(BRIDGE_PARENT_STATUS, statusWithoutA1);

      // Explicitly navigate to d2 -> cancels pending ?session=a1 deep link!
      selectMobileQueueItem(env, "Topic D2", "mobile-tab-agents");
      const statusWithD2AndA1 = (includeA1) => JSON.stringify({
        type: "parent.status",
        trayKey: "anonymous:1",
        trayLabel: "tray 1",
        overlay: "none",
        paneView: { focusedPane: "1" },
        agentQueue: {
          sidePaneOpen: true,
          openDiscussionId: "d2",
          sessions: [
            { kind: "discussion", id: "d2", topic: "Topic D2", state: "needs_action", stateLabel: "Action", summaryRevision: 2 },
            ...(includeA1
              ? [{ kind: "agent", id: "a1", provider: "codex", state: "idle", stateLabel: "Idle", trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "2" }]
              : []),
          ],
        },
        panes: [
          { trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "1", busy: false, focused: true, activeTray: true },
          ...(includeA1
            ? [{ trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "2", busy: true, focused: false, activeTray: true, agentSessionId: "a1" }]
            : []),
        ],
      });
      ws.simulateFrame(BRIDGE_PARENT_STATUS, statusWithD2AndA1(false));
      ws.simulateFrame(BRIDGE_UI_EVENT, JSON.stringify({ event: "discussionDetail", discussion: makeDetail({ id: "d2", topic: "Topic D2", summaryRevision: 2 }) }));

      composeInput.focus();
      composeInput.value = "private D2 draft";
      composeInput.dispatchEvent(new FakeEvent("input"));

      // Now a1 appears in status while d2 is open -> deep link was cancelled, MUST stay on d2!
      ws.simulateFrame(BRIDGE_PARENT_STATUS, statusWithD2AndA1(true));
      assert.equal(composeInput.value, "private D2 draft", "R12-H2A: cancelled ?session=a1 deep link must not steal d2 composer");
      ws.sent.length = 0;
      composeForm.dispatchEvent(new FakeEvent("submit", { bubbles: true, cancelable: true }));
      assert.equal(
        env.decodedFrames(ws).some((f) => f.kind === BROWSER_AGENT_ACTION && f.json?.action === "injectPrompt"),
        false,
        "R12-H2A: submit after cancelled deep link must NOT injectPrompt into a1",
      );
      const d2Nudge = env.decodedFrames(ws).find((f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "nudge");
      assert.ok(d2Nudge && d2Nudge.json.discussionId === "d2", "R12-H2A: submit must route to d2");

      // Service-worker immediate openSession while composer focused on d2 MUST blur composer &
      // clear visible text so continued typing cannot cross destinations!
      composeInput.focus();
      composeInput.value = "new D2 note";
      composeInput.dispatchEvent(new FakeEvent("input"));
      fakeSw.dispatchEvent(Object.assign(new FakeEvent("message"), { data: { type: "openSession", sessionId: "a1" } }));
      assert.notEqual(env.document.activeElement, composeInput, "R12-H2A: SW openSession must blur composer");
      assert.equal(composeInput.value, "", "R12-H2A: SW openSession must clear visible text");
    } finally {
      env.cleanup();
    }
  }

  // Delayed ?session=a1 resolving WITHOUT intervening local navigation MUST blur composer and
  // NOT restore parked drafts while still notifying parent focus!
  {
    const env = createBrowserEnv(MOBILE_HTML, { search: "?session=a1" });
    try {
      vm.runInContext(MOBILE_JS, env.ctx);
      await new Promise((resolve) => setImmediate(resolve));
      const ws = env.sockets[0];
      ws.simulateOpen();
      const composeInput = env.document.getElementById("mobile-compose-input");
      composeInput.focus();
      composeInput.value = "early text";
      ws.sent.length = 0;
      ws.simulateFrame(
        BRIDGE_PARENT_STATUS,
        JSON.stringify({
          type: "parent.status",
          trayKey: "anonymous:1",
          trayLabel: "tray 1",
          overlay: "none",
          paneView: { focusedPane: "2" },
          agentQueue: {
            sidePaneOpen: true,
            openDiscussionId: "",
            sessions: [
              { kind: "agent", id: "a1", provider: "codex", state: "idle", stateLabel: "Idle", trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "2" },
            ],
          },
          panes: [{ trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "2", busy: true, focused: true, activeTray: true, agentSessionId: "a1" }],
        }),
      );
      assert.notEqual(env.document.activeElement, composeInput, "R12-H2A: initial deep link resolution must blur composer");
      assert.equal(composeInput.value, "", "R12-H2A: initial deep link resolution must clear unbound text");
      assert.ok(
        env.decodedFrames(ws).some((f) => f.kind === BROWSER_AGENT_ACTION && f.json?.action === "focus" && f.json?.sessionId === "a1"),
        "R12-H2A: valid epoch-matched deep link must notify parent focus",
      );
    } finally {
      env.cleanup();
    }
  }

  // ---------------------------------------------------------------------------
  // 4. R12-H2B: Shared Send button gesture spanning deferred confirmed handoff
  //    MUST cancel and emit ZERO "\r" or text to the newly focused agent a1!
  // ---------------------------------------------------------------------------
  {
    const env = createBrowserEnv(MOBILE_HTML);
    try {
      vm.runInContext(MOBILE_JS, env.ctx);
      await new Promise((resolve) => setImmediate(resolve));
      const ws = env.sockets[0];
      ws.simulateOpen();
      const composeForm = env.document.getElementById("mobile-compose-form");
      const composeInput = env.document.getElementById("mobile-compose-input");
      const composeSendBtn = env.document.getElementById("mobile-compose-send");

      const statusForHandoff = (withA1) => JSON.stringify({
        type: "parent.status",
        trayKey: "anonymous:1",
        trayLabel: "tray 1",
        overlay: "none",
        paneView: { focusedPane: withA1 ? "2" : "1" },
        agentQueue: {
          sidePaneOpen: true,
          openDiscussionId: withA1 ? "" : "d1",
          sessions: [
            { kind: "discussion", id: "d1", topic: "Topic D1", state: "seen_idle", stateLabel: "Idle", summaryRevision: 3 },
            ...(withA1
              ? [{ kind: "agent", id: "a1", provider: "codex", state: "idle", stateLabel: "Idle", trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "2" }]
              : []),
          ],
        },
        panes: [
          { trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "1", busy: false, focused: !withA1, activeTray: true },
          ...(withA1
            ? [{ trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "2", busy: true, focused: true, activeTray: true, agentSessionId: "a1" }]
            : []),
        ],
      });

      ws.simulateFrame(BRIDGE_PARENT_STATUS, statusForHandoff(false));
      selectMobileQueueItem(env, "Topic D1", "mobile-tab-agents");
      ws.simulateFrame(
        BRIDGE_UI_EVENT,
        JSON.stringify({
          event: "discussionDetail",
          discussion: makeDetail({ id: "d1", topic: "Topic D1", summaryRevision: 3, handoffEligible: true }),
        }),
      );

      // Step 1: Submit handoff from d1 and receive ok=true while a1 is NOT yet in status.
      ws.sent.length = 0;
      findButtonByText(env.document.getElementById("mobile-discussion-bar"), "Hand off").click();
      env.document.getElementById("mobile-handoff-submit-btn").click();
      const hoReq = env.decodedFrames(ws).find((f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "handoff");
      assert.ok(hoReq);
      ws.simulateFrame(
        BRIDGE_UI_EVENT,
        JSON.stringify({
          event: "discussionHandoffResult",
          requestId: hoReq.json.requestId,
          discussionId: "d1",
          ok: true,
          sessionId: "a1",
        }),
      );

      // Step 2: Enter follow-up draft on d1, start pointerdown on Send button.
      composeInput.focus();
      composeInput.value = "follow-up for d1";
      composeInput.dispatchEvent(new FakeEvent("input"));
      composeSendBtn.dispatchEvent(
        Object.assign(new FakeEvent("pointerdown", { bubbles: true, cancelable: true }), {
          pointerId: 77,
          pointerType: "touch",
          isPrimary: true,
        }),
      );

      // Step 3: Authoritative status arrives with a1 -> triggers deferred confirmed handoff switch!
      ws.sent.length = 0;
      ws.simulateFrame(BRIDGE_PARENT_STATUS, statusForHandoff(true));
      assert.equal(composeInput.value, "", "R12-H2B: deferred handoff clears d1 follow-up draft");

      // Step 4: Release pointer + activate Send button (both click AND submit!) -> MUST emit ZERO
      // sendInput ("\r") or injectPrompt to a1!
      env.window.dispatchEvent(
        Object.assign(new FakeEvent("pointerup", { bubbles: true }), {
          pointerId: 77,
          pointerType: "touch",
        }),
      );
      const clickEvt = new FakeEvent("click", { bubbles: true, cancelable: true });
      composeSendBtn.dispatchEvent(clickEvt);
      assert.equal(clickEvt.defaultPrevented, true, "R12-H2B: stale Send click must be prevented");
      composeForm.dispatchEvent(new FakeEvent("submit", { bubbles: true, cancelable: true }));
      const leakedFrames = env.decodedFrames(ws).filter(
        (f) => f.kind === BROWSER_PANE_INPUT ||
          (f.kind === BROWSER_AGENT_ACTION &&
           (f.json?.action === "sendInput" || f.json?.action === "injectPrompt")),
      );
      assert.deepEqual(
        leakedFrames,
        [],
        "R12-H2B: Send gesture spanning confirmed handoff must NOT emit '\\r' or input to a1",
      );

      // Step 5: Subsequent deliberate interaction on a1 works cleanly!
      composeInput.focus();
      composeInput.value = "deliberate message to a1";
      composeInput.dispatchEvent(new FakeEvent("input"));
      ws.sent.length = 0;
      composeForm.dispatchEvent(new FakeEvent("submit", { bubbles: true, cancelable: true }));
      const intentional = env.decodedFrames(ws).find(
        (f) => f.kind === BROWSER_AGENT_ACTION && f.json?.action === "injectPrompt",
      );
      assert.ok(intentional && intentional.json.sessionId === "a1" && intentional.json.initialPrompt === "deliberate message to a1");
    } finally {
      env.cleanup();
    }
  }
}

async function testDesktopAndMobileRound13Hardening() {
  const BROWSER_AGENT_ACTION = "B";
  const findAll = (root, pred) => {
    const out = [];
    const visit = (node) => {
      if (!node) {
        return;
      }
      if (pred(node)) {
        out.push(node);
      }
      for (const child of (node.children || [])) {
        visit(child);
      }
    };
    visit(root);
    return out;
  };
  // ---------------------------------------------------------------------------
  // 1. R13-H1A: Mobile pointerdown -> pointerup -> confirmed handoff -> click
  //    -> submit MUST still prevent click and emit ZERO "\r" or input to a1,
  //    while a subsequent intentional Send tap on a1 works cleanly!
  // ---------------------------------------------------------------------------
  {
    const env = createBrowserEnv(MOBILE_HTML);
    try {
      vm.runInContext(MOBILE_JS, env.ctx);
      await new Promise((resolve) => setImmediate(resolve));
      const ws = env.sockets[0];
      ws.simulateOpen();
      const composeForm = env.document.getElementById("mobile-compose-form");
      const composeInput = env.document.getElementById("mobile-compose-input");
      const composeSendBtn = env.document.getElementById("mobile-compose-send");

      const statusForHandoff = (withA1) => JSON.stringify({
        type: "parent.status",
        trayKey: "anonymous:1",
        trayLabel: "tray 1",
        overlay: "none",
        paneView: { focusedPane: withA1 ? "2" : "1" },
        agentQueue: {
          sidePaneOpen: true,
          openDiscussionId: withA1 ? "" : "d1",
          sessions: [
            { kind: "discussion", id: "d1", topic: "Topic D1", state: "seen_idle", stateLabel: "Idle", summaryRevision: 3 },
            ...(withA1
              ? [{ kind: "agent", id: "a1", provider: "codex", state: "idle", stateLabel: "Idle", trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "2" }]
              : []),
          ],
        },
        panes: [
          { trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "1", busy: false, focused: !withA1, activeTray: true },
          ...(withA1
            ? [{ trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "2", busy: true, focused: true, activeTray: true, agentSessionId: "a1" }]
            : []),
        ],
      });

      ws.simulateFrame(BRIDGE_PARENT_STATUS, statusForHandoff(false));
      selectMobileQueueItem(env, "Topic D1", "mobile-tab-agents");
      ws.simulateFrame(
        BRIDGE_UI_EVENT,
        JSON.stringify({
          event: "discussionDetail",
          discussion: makeDetail({ id: "d1", topic: "Topic D1", summaryRevision: 3, handoffEligible: true }),
        }),
      );

      ws.sent.length = 0;
      findButtonByText(env.document.getElementById("mobile-discussion-bar"), "Hand off").click();
      env.document.getElementById("mobile-handoff-submit-btn").click();
      const hoReq = env.decodedFrames(ws).find((f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "handoff");
      assert.ok(hoReq);
      ws.simulateFrame(
        BRIDGE_UI_EVENT,
        JSON.stringify({
          event: "discussionHandoffResult",
          requestId: hoReq.json.requestId,
          discussionId: "d1",
          ok: true,
          sessionId: "a1",
        }),
      );

      composeInput.focus();
      composeInput.value = "follow-up before release";
      composeInput.dispatchEvent(new FakeEvent("input"));
      composeSendBtn.dispatchEvent(
        Object.assign(new FakeEvent("pointerdown", { bubbles: true, cancelable: true }), {
          pointerId: 88,
          pointerType: "touch",
          isPrimary: true,
        }),
      );
      // Pointer releases BEFORE the deferred handoff status arrives!
      env.window.dispatchEvent(
        Object.assign(new FakeEvent("pointerup", { bubbles: true }), {
          pointerId: 88,
          pointerType: "touch",
        }),
      );

      // Authoritative status with a1 arrives between pointerup and click!
      ws.sent.length = 0;
      ws.simulateFrame(BRIDGE_PARENT_STATUS, statusForHandoff(true));
      assert.equal(composeInput.value, "", "R13-H1A: handoff clears d1 follow-up draft");

      const clickEvt = new FakeEvent("click", { bubbles: true, cancelable: true });
      composeSendBtn.dispatchEvent(clickEvt);
      assert.equal(clickEvt.defaultPrevented, true, "R13-H1A: click after pointerup->handoff must be prevented");
      if (!clickEvt.defaultPrevented) {
        composeForm.dispatchEvent(new FakeEvent("submit", { bubbles: true, cancelable: true }));
      }
      const leaked = env.decodedFrames(ws).filter(
        (f) => f.kind === BROWSER_PANE_INPUT ||
          (f.kind === BROWSER_AGENT_ACTION &&
           (f.json?.action === "sendInput" || f.json?.action === "injectPrompt")),
      );
      assert.deepEqual(leaked, [], "R13-H1A: pointerup->handoff->click must NOT emit '\\r' or input to a1");

      // Subsequent deliberate tap on a1 works cleanly!
      ws.sent.length = 0;
      composeInput.focus();
      composeInput.value = "deliberate a1 message";
      composeInput.dispatchEvent(new FakeEvent("input"));
      composeSendBtn.dispatchEvent(
        Object.assign(new FakeEvent("pointerdown", { bubbles: true, cancelable: true }), {
          pointerId: 89,
          pointerType: "touch",
          isPrimary: true,
        }),
      );
      env.window.dispatchEvent(
        Object.assign(new FakeEvent("pointerup", { bubbles: true }), {
          pointerId: 89,
          pointerType: "touch",
        }),
      );
      const nextClick = new FakeEvent("click", { bubbles: true, cancelable: true });
      composeSendBtn.dispatchEvent(nextClick);
      assert.equal(nextClick.defaultPrevented, false, "R13-H1A: deliberate tap on a1 must not be prevented");
      composeForm.dispatchEvent(new FakeEvent("submit", { bubbles: true, cancelable: true }));
      const sentIntentional = env.decodedFrames(ws).find(
        (f) => f.kind === BROWSER_AGENT_ACTION && f.json?.action === "injectPrompt",
      );
      assert.ok(sentIntentional && sentIntentional.json.sessionId === "a1" && sentIntentional.json.initialPrompt === "deliberate a1 message");
    } finally {
      env.cleanup();
    }
  }

  // ---------------------------------------------------------------------------
  // 2. R13-H1B: Keyboard Space/Enter activation on focused Send button spanning
  //    confirmed handoff MUST blur Send button, prevent keyup & click, emit ZERO
  //    "\r" or input to a1, and allow subsequent deliberate keyboard Send on a1!
  // ---------------------------------------------------------------------------
  for (const keyName of [" ", "Enter"]) {
    const env = createBrowserEnv(MOBILE_HTML);
    try {
      vm.runInContext(MOBILE_JS, env.ctx);
      await new Promise((resolve) => setImmediate(resolve));
      const ws = env.sockets[0];
      ws.simulateOpen();
      const composeForm = env.document.getElementById("mobile-compose-form");
      const composeInput = env.document.getElementById("mobile-compose-input");
      const composeSendBtn = env.document.getElementById("mobile-compose-send");

      const statusForHandoff = (withA1) => JSON.stringify({
        type: "parent.status",
        trayKey: "anonymous:1",
        trayLabel: "tray 1",
        overlay: "none",
        paneView: { focusedPane: withA1 ? "2" : "1" },
        agentQueue: {
          sidePaneOpen: true,
          openDiscussionId: withA1 ? "" : "d1",
          sessions: [
            { kind: "discussion", id: "d1", topic: "Topic D1", state: "seen_idle", stateLabel: "Idle", summaryRevision: 3 },
            ...(withA1
              ? [{ kind: "agent", id: "a1", provider: "codex", state: "idle", stateLabel: "Idle", trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "2" }]
              : []),
          ],
        },
        panes: [
          { trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "1", busy: false, focused: !withA1, activeTray: true },
          ...(withA1
            ? [{ trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "2", busy: true, focused: true, activeTray: true, agentSessionId: "a1" }]
            : []),
        ],
      });

      ws.simulateFrame(BRIDGE_PARENT_STATUS, statusForHandoff(false));
      selectMobileQueueItem(env, "Topic D1", "mobile-tab-agents");
      ws.simulateFrame(
        BRIDGE_UI_EVENT,
        JSON.stringify({
          event: "discussionDetail",
          discussion: makeDetail({ id: "d1", topic: "Topic D1", summaryRevision: 3, handoffEligible: true }),
        }),
      );

      ws.sent.length = 0;
      findButtonByText(env.document.getElementById("mobile-discussion-bar"), "Hand off").click();
      env.document.getElementById("mobile-handoff-submit-btn").click();
      const hoReq = env.decodedFrames(ws).find((f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "handoff");
      assert.ok(hoReq);
      ws.simulateFrame(
        BRIDGE_UI_EVENT,
        JSON.stringify({
          event: "discussionHandoffResult",
          requestId: hoReq.json.requestId,
          discussionId: "d1",
          ok: true,
          sessionId: "a1",
        }),
      );

      composeInput.value = "follow-up for keyboard send";
      composeInput.dispatchEvent(new FakeEvent("input"));
      composeSendBtn.focus();
      assert.equal(env.document.activeElement, composeSendBtn);
      composeSendBtn.dispatchEvent(
        Object.assign(new FakeEvent("keydown", { bubbles: true, cancelable: true }), { key: keyName }),
      );

      // Confirmed implementer arrives while Space/Enter is held on Send!
      ws.sent.length = 0;
      ws.simulateFrame(BRIDGE_PARENT_STATUS, statusForHandoff(true));
      assert.notEqual(
        env.document.activeElement,
        composeSendBtn,
        `R13-H1B (${keyName}): automatic handoff must blur focused Send button`,
      );
      assert.equal(composeInput.value, "");

      const keyupEvt = Object.assign(new FakeEvent("keyup", { bubbles: true, cancelable: true }), { key: keyName });
      env.window.dispatchEvent(keyupEvt);
      assert.equal(keyupEvt.defaultPrevented, true, `R13-H1B (${keyName}): stale keyup must be prevented`);

      // Even if a browser/harness still fires synthetic click & submit, both MUST be blocked!
      const clickEvt = new FakeEvent("click", { bubbles: true, cancelable: true });
      composeSendBtn.dispatchEvent(clickEvt);
      assert.equal(clickEvt.defaultPrevented, true, `R13-H1B (${keyName}): stale keyboard click must be prevented`);
      composeForm.dispatchEvent(new FakeEvent("submit", { bubbles: true, cancelable: true }));
      const leaked = env.decodedFrames(ws).filter(
        (f) => f.kind === BROWSER_PANE_INPUT ||
          (f.kind === BROWSER_AGENT_ACTION &&
           (f.json?.action === "sendInput" || f.json?.action === "injectPrompt")),
      );
      assert.deepEqual(leaked, [], `R13-H1B (${keyName}): held keyboard Send across handoff must emit ZERO input to a1`);

      // Subsequent intentional keyboard activation on a1 succeeds!
      ws.sent.length = 0;
      composeInput.value = "intentional keyboard msg";
      composeInput.dispatchEvent(new FakeEvent("input"));
      composeSendBtn.focus();
      const nextKd = Object.assign(new FakeEvent("keydown", { bubbles: true, cancelable: true }), { key: keyName });
      composeSendBtn.dispatchEvent(nextKd);
      assert.equal(nextKd.defaultPrevented, false);
      const nextKu = Object.assign(new FakeEvent("keyup", { bubbles: true, cancelable: true }), { key: keyName });
      composeSendBtn.dispatchEvent(nextKu);
      assert.equal(nextKu.defaultPrevented, false);
      const nextClick = new FakeEvent("click", { bubbles: true, cancelable: true });
      composeSendBtn.dispatchEvent(nextClick);
      assert.equal(nextClick.defaultPrevented, false);
      composeForm.dispatchEvent(new FakeEvent("submit", { bubbles: true, cancelable: true }));
      const intentional = env.decodedFrames(ws).find(
        (f) => f.kind === BROWSER_AGENT_ACTION && f.json?.action === "injectPrompt",
      );
      assert.ok(intentional && intentional.json.sessionId === "a1" && intentional.json.initialPrompt === "intentional keyboard msg");
    } finally {
      env.cleanup();
    }
  }

  // ---------------------------------------------------------------------------
  // 3. R13-M1: Unchanged authoritative discussion status arriving mid-Send
  //    (pointerdown -> identical d1 status -> pointerup -> click -> submit)
  //    MUST NOT cancel an intentional discussion Send!
  // ---------------------------------------------------------------------------
  {
    const env = createBrowserEnv(MOBILE_HTML);
    try {
      vm.runInContext(MOBILE_JS, env.ctx);
      await new Promise((resolve) => setImmediate(resolve));
      const ws = env.sockets[0];
      ws.simulateOpen();
      const composeForm = env.document.getElementById("mobile-compose-form");
      const composeInput = env.document.getElementById("mobile-compose-input");
      const composeSendBtn = env.document.getElementById("mobile-compose-send");

      const statusD1 = JSON.stringify({
        type: "parent.status",
        trayKey: "anonymous:1",
        trayLabel: "tray 1",
        overlay: "none",
        paneView: { focusedPane: "1" },
        agentQueue: {
          sidePaneOpen: true,
          openDiscussionId: "d1",
          sessions: [
            { kind: "discussion", id: "d1", topic: "Topic D1", state: "needs_action", stateLabel: "Action", summaryRevision: 2 },
          ],
        },
        panes: [{ trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "1", busy: false, focused: true, activeTray: true }],
      });
      ws.simulateFrame(BRIDGE_PARENT_STATUS, statusD1);
      selectMobileQueueItem(env, "Topic D1", "mobile-tab-agents");
      ws.simulateFrame(
        BRIDGE_UI_EVENT,
        JSON.stringify({
          event: "discussionDetail",
          discussion: makeDetail({ id: "d1", topic: "Topic D1", summaryRevision: 2 }),
        }),
      );

      composeInput.focus();
      composeInput.value = "legitimate discussion nudge";
      composeInput.dispatchEvent(new FakeEvent("input"));
      ws.sent.length = 0;

      composeSendBtn.dispatchEvent(
        Object.assign(new FakeEvent("pointerdown", { bubbles: true, cancelable: true }), {
          pointerId: 91,
          pointerType: "touch",
          isPrimary: true,
        }),
      );
      // Identical unchanged status refresh arrives while finger is on Send!
      ws.simulateFrame(BRIDGE_PARENT_STATUS, statusD1);
      env.window.dispatchEvent(
        Object.assign(new FakeEvent("pointerup", { bubbles: true }), {
          pointerId: 91,
          pointerType: "touch",
        }),
      );
      const clickEvt = new FakeEvent("click", { bubbles: true, cancelable: true });
      composeSendBtn.dispatchEvent(clickEvt);
      assert.equal(clickEvt.defaultPrevented, false, "R13-M1: unchanged status must NOT cancel intentional discussion Send");
      composeForm.dispatchEvent(new FakeEvent("submit", { bubbles: true, cancelable: true }));
      const nudges = env.decodedFrames(ws).filter(
        (f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "nudge",
      );
      assert.equal(nudges.length, 1, "R13-M1: intentional discussion Send must emit exactly 1 nudge");
      assert.equal(nudges[0].json.discussionId, "d1");
    } finally {
      env.cleanup();
    }
  }

  // ---------------------------------------------------------------------------
  // 4. R13-M2: Malformed decision page placing a second option ("KEEP") AFTER
  //    an incomplete option 0 ("PART", optionTotalBytes: 12) MUST be rejected on
  //    BOTH Desktop and Mobile before exposing "KEEP" for selection!
  // ---------------------------------------------------------------------------
  const runR13M2ForClient = async (isMobile) => {
    const env = createBrowserEnv(isMobile ? MOBILE_HTML : BROWSER_HTML);
    try {
      if (isMobile) {
        vm.runInContext(MOBILE_JS, env.ctx);
      } else {
        vm.runInContext(BROWSER_DISCUSSION_JS, env.ctx);
        vm.runInContext(BROWSER_CLIENT_JS, env.ctx);
      }
      await new Promise((resolve) => setImmediate(resolve));
      const ws = env.sockets[0];
      ws.simulateOpen();
      const baseStatus = JSON.stringify({
        type: "parent.status",
        trayKey: "anonymous:1",
        trayLabel: "tray 1",
        overlay: "none",
        paneView: { focusedPane: "1" },
        agentQueue: {
          sidePaneOpen: true,
          openDiscussionId: "d-r13-m2",
          sessions: [
            { kind: "discussion", id: "d-r13-m2", topic: "R13-M2", state: "needs_action", stateLabel: "Action", summaryRevision: 4 },
          ],
        },
        panes: [{ trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "1", busy: false, focused: true, activeTray: true }],
      });
      ws.simulateFrame(BRIDGE_PARENT_STATUS, baseStatus);
      if (isMobile) {
        selectMobileQueueItem(env, "R13-M2", "mobile-tab-agents");
      }
      ws.simulateFrame(
        BRIDGE_UI_EVENT,
        JSON.stringify({
          event: "discussionDetail",
          discussion: makeDetail({
            id: "d-r13-m2",
            topic: "R13-M2",
            summaryRevision: 4,
            decisionsTruncated: true,
            totalBatchedUserDecisions: 1,
            batchedUserDecisions: [
              { id: "u", question: "Which?", options: [], optionsElided: true, optionsTruncated: true, totalOptions: 2 },
            ],
          }),
        }),
      );
      ws.sent.length = 0;
      const bodyRoot = env.document.getElementById(isMobile ? "mobile-discussion-body" : "discussion-body");
      findButtonByText(bodyRoot, "Load full decisions").click();
      const pageReq = env.decodedFrames(ws).find(
        (f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "loadDecisions",
      );
      assert.ok(pageReq);

      ws.sent.length = 0;
      ws.simulateFrame(
        BRIDGE_UI_EVENT,
        JSON.stringify({
          event: "discussionDecisionsPage",
          discussionId: "d-r13-m2",
          requestId: pageReq.json.requestId,
          summaryRevision: 4,
          fromIndex: 0,
          fromOptionIndex: 0,
          fromField: "",
          fromByteOffset: 0,
          nextIndex: 0,
          nextOptionIndex: 0,
          nextField: "option",
          nextByteOffset: 4,
          totalDecisions: 1,
          hasMore: true,
          decisions: [
            {
              id: "u",
              question: "Which?",
              options: ["PART", "KEEP"],
              optionTokens: ["0123456789abcdef", "16e5579394b655af"],
              optionTotalBytes: 12,
              optionsTruncated: true,
              totalOptions: 2,
            },
          ],
        }),
      );
      assert.ok(
        env.decodedFrames(ws).some((f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "refreshDetail"),
        `R13-M2 (${isMobile ? "Mobile" : "Desktop"}): option following incomplete option must trigger refreshDetail`,
      );
      const keepBtn = findAll(bodyRoot, (el) => el.tagName === "BUTTON" && (el.textContent || "").includes("KEEP"));
      assert.equal(
        keepBtn.filter((b) => !b.disabled).length,
        0,
        `R13-M2 (${isMobile ? "Mobile" : "Desktop"}): 'KEEP' following incomplete option MUST NOT be enabled`,
      );
    } finally {
      env.cleanup();
    }
  };
  await runR13M2ForClient(false);
  await runR13M2ForClient(true);

  // ---------------------------------------------------------------------------
  // 5. R13-M3: Delayed URL deep link (?session=a1) MUST survive automatic
  //    initial fallback to d2 (with no explicit user navigation) and resolve
  //    cleanly when a1 arrives in a subsequent status frame!
  // ---------------------------------------------------------------------------
  {
    const env = createBrowserEnv(MOBILE_HTML, { search: "?session=a1" });
    try {
      vm.runInContext(MOBILE_JS, env.ctx);
      await new Promise((resolve) => setImmediate(resolve));
      const ws = env.sockets[0];
      ws.simulateOpen();
      const composeInput = env.document.getElementById("mobile-compose-input");

      // Status 1: Only d2 exists -> automatic initial fallback selects d2.
      ws.simulateFrame(
        BRIDGE_PARENT_STATUS,
        JSON.stringify({
          type: "parent.status",
          trayKey: "anonymous:1",
          trayLabel: "tray 1",
          overlay: "none",
          paneView: { focusedPane: "1" },
          agentQueue: {
            sidePaneOpen: true,
            openDiscussionId: "",
            sessions: [
              { kind: "discussion", id: "d2", topic: "Topic D2", state: "needs_action", stateLabel: "Action", summaryRevision: 2 },
            ],
          },
          panes: [{ trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "1", busy: false, focused: true, activeTray: true }],
        }),
      );
      assert.equal(composeInput.placeholder, "Nudge discussion...", "R13-M3: automatic initial fallback opens d2");

      // Status 2: a1 arrives with NO intervening explicit user navigation ->
      // delayed ?session=a1 MUST resolve, send focus for a1, and blur composer!
      composeInput.focus();
      composeInput.value = "transient text";
      ws.sent.length = 0;
      ws.simulateFrame(
        BRIDGE_PARENT_STATUS,
        JSON.stringify({
          type: "parent.status",
          trayKey: "anonymous:1",
          trayLabel: "tray 1",
          overlay: "none",
          paneView: { focusedPane: "1" },
          agentQueue: {
            sidePaneOpen: true,
            openDiscussionId: "",
            sessions: [
              { kind: "discussion", id: "d2", topic: "Topic D2", state: "needs_action", stateLabel: "Action", summaryRevision: 2 },
              { kind: "agent", id: "a1", provider: "codex", state: "idle", stateLabel: "Idle", trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "2" },
            ],
          },
          panes: [
            { trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "1", busy: false, focused: true, activeTray: true },
            { trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "2", busy: true, focused: false, activeTray: true, agentSessionId: "a1" },
          ],
        }),
      );
      assert.equal(composeInput.placeholder, "Message agent...", "R13-M3: delayed ?session=a1 must resolve after auto-fallback");
      assert.notEqual(env.document.activeElement, composeInput, "R13-M3: delayed ?session=a1 resolution must blur composer");
      assert.equal(composeInput.value, "", "R13-M3: delayed ?session=a1 resolution must clear visible text");
      assert.ok(
        env.decodedFrames(ws).some((f) => f.kind === BROWSER_AGENT_ACTION && f.json?.action === "focus" && f.json?.sessionId === "a1"),
        "R13-M3: delayed ?session=a1 resolution must notify parent focus for a1",
      );
    } finally {
      env.cleanup();
    }
  }

  // ---------------------------------------------------------------------------
  // 6. R13-M4: Trailing-whitespace authoritative workspace path ("/tmp/project ")
  //    MUST be preserved verbatim in hint matching AND create submission on BOTH
  //    Desktop and Mobile (never trimmed to "/tmp/project")!
  // ---------------------------------------------------------------------------
  const trailingSpacePath = "/tmp/project ";
  {
    const env = createBrowserEnv(BROWSER_HTML);
    try {
      vm.runInContext(BROWSER_DISCUSSION_JS, env.ctx);
      vm.runInContext(BROWSER_CLIENT_JS, env.ctx);
      await new Promise((resolve) => setImmediate(resolve));
      const ws = env.sockets[0];
      ws.simulateOpen();
      ws.simulateFrame(
        BRIDGE_PARENT_STATUS,
        JSON.stringify({
          type: "parent.status",
          trayKey: "anonymous:1",
          trayLabel: "tray 1",
          overlay: "none",
          agentQueue: {
            sidePaneOpen: true,
            activeWorkspacePath: trailingSpacePath,
            activeWorkspaceIsGit: true,
            sessions: [],
          },
          panes: [{ trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "1", busy: false, focused: true, activeTray: true }],
        }),
      );
      env.document.getElementById("agent-launch-discussion").click();
      const wsInput = env.document.getElementById("discussion-create-workspace");
      const wsHint = env.document.getElementById("discussion-create-workspace-hint");
      const topicInput = env.document.getElementById("discussion-create-topic");
      assert.equal(wsInput.value, trailingSpacePath, "R13-M4 Desktop: trailing-space path preserved in input");
      assert.ok((wsHint.textContent || "").includes("Detected Git repository"), "R13-M4 Desktop: hint matches exact trailing-space path");
      topicInput.value = "Trailing space dir topic";
      ws.sent.length = 0;
      env.document.getElementById("discussion-create-submit").click();
      const createFrame = env.decodedFrames(ws).find(
        (f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "create",
      );
      assert.ok(createFrame);
      assert.equal(createFrame.json.workspacePath, trailingSpacePath, "R13-M4 Desktop: create must preserve trailing space verbatim");
    } finally {
      env.cleanup();
    }
  }
  {
    const env = createBrowserEnv(MOBILE_HTML);
    try {
      vm.runInContext(MOBILE_JS, env.ctx);
      await new Promise((resolve) => setImmediate(resolve));
      const ws = env.sockets[0];
      ws.simulateOpen();
      ws.simulateFrame(
        BRIDGE_PARENT_STATUS,
        JSON.stringify({
          type: "parent.status",
          trayKey: "anonymous:1",
          trayLabel: "tray 1",
          overlay: "none",
          agentQueue: {
            sidePaneOpen: true,
            activeWorkspacePath: trailingSpacePath,
            activeWorkspaceIsGit: true,
            sessions: [],
          },
          panes: [{ trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "1", busy: false, focused: true, activeTray: true }],
        }),
      );
      env.document.getElementById("mobile-new-btn").click();
      const discProviderBtn = env.document.querySelector("#mobile-provider-picker button[data-provider='discussion']");
      assert.ok(discProviderBtn);
      discProviderBtn.click();
      const wsInput = env.document.getElementById("mobile-discussion-workspace");
      const wsHint = env.document.getElementById("mobile-discussion-workspace-hint");
      const promptInput = env.document.getElementById("mobile-initial-prompt");
      assert.equal(wsInput.value, trailingSpacePath, "R13-M4 Mobile: trailing-space path preserved in input");
      assert.ok((wsHint.textContent || "").includes("Detected Git repository"), "R13-M4 Mobile: hint matches exact trailing-space path");
      promptInput.value = "Mobile trailing space dir topic";
      ws.sent.length = 0;
      env.document.getElementById("mobile-launch-btn").click();
      const createFrame = env.decodedFrames(ws).find(
        (f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "create",
      );
      assert.ok(createFrame);
      assert.equal(createFrame.json.workspacePath, trailingSpacePath, "R13-M4 Mobile: create must preserve trailing space verbatim");
    } finally {
      env.cleanup();
    }
  }
}

async function testDesktopAndMobileRound14Hardening() {
  const BROWSER_AGENT_ACTION = "B";
  const findAll = (root, pred) => {
    const out = [];
    const visit = (node) => {
      if (!node) {
        return;
      }
      if (pred(node)) {
        out.push(node);
      }
      for (const child of (node.children || [])) {
        visit(child);
      }
    };
    visit(root);
    return out;
  };
  assert.equal(
    BROWSER_PANE_INPUT,
    "4",
    "R14-L1: global BROWSER_PANE_INPUT must match application_message_discriminators.h ('4')",
  );

  // ---------------------------------------------------------------------------
  // 1. R14-H1A: Explicit destination switch during held Send (both to agent
  //    with saved draft AND to shell pane verified with real discriminator "4")
  //    MUST preserve cancellation ownership and emit ZERO unintended frames!
  // ---------------------------------------------------------------------------
  for (const targetKind of ["agent", "shell"]) {
    const env = createBrowserEnv(MOBILE_HTML);
    try {
      vm.runInContext(MOBILE_JS, env.ctx);
      await new Promise((resolve) => setImmediate(resolve));
      const ws = env.sockets[0];
      ws.simulateOpen();
      const composeForm = env.document.getElementById("mobile-compose-form");
      const composeInput = env.document.getElementById("mobile-compose-input");
      const composeSendBtn = env.document.getElementById("mobile-compose-send");

      ws.simulateFrame(
        BRIDGE_PARENT_STATUS,
        JSON.stringify({
          type: "parent.status",
          trayKey: "anonymous:1",
          trayLabel: "tray 1",
          overlay: "none",
          paneView: { focusedPane: "1" },
          agentQueue: {
            sidePaneOpen: false,
            openDiscussionId: "",
            sessions: [
              {
                kind: "agent",
                id: "a1",
                provider: "codex",
                providerLabel: "Codex",
                trayKey: "anonymous:1",
                trayLabel: "tray 1",
                paneId: "1",
                state: "idle",
                stateLabel: "Idle",
                promptSnippet: "Existing agent",
              },
              {
                kind: "discussion",
                id: "d1",
                topic: "R14-H1A Topic",
                state: "needs_action",
                stateLabel: "Action",
                summaryRevision: 1,
              },
            ],
          },
          panes: [
            { trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "1", agentSessionId: "a1", busy: true, focused: true, activeTray: true },
            { trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "2", busy: false, focused: false, activeTray: true },
          ],
        }),
      );

      // Save an unsent draft on agent a1 (or shell pane 2) first, then switch to d1.
      if (targetKind === "agent") {
        selectMobileQueueItem(env, "Codex", "mobile-tab-agents");
        composeInput.value = "unsent draft for agent";
        composeInput.dispatchEvent(new FakeEvent("input"));
      } else {
        selectMobileQueueItem(env, "pane 2", "mobile-tab-panes");
        composeInput.value = "";
        composeInput.dispatchEvent(new FakeEvent("input"));
      }

      selectMobileQueueItem(env, "R14-H1A Topic", "mobile-tab-agents");
      ws.simulateFrame(
        BRIDGE_UI_EVENT,
        JSON.stringify({
          event: "discussionDetail",
          discussion: makeDetail({ id: "d1", topic: "R14-H1A Topic", summaryRevision: 1 }),
        }),
      );
      composeInput.value = "nudge draft on d1";
      composeInput.dispatchEvent(new FakeEvent("input"));
      ws.sent.length = 0;

      // Press Send on d1, then explicitly navigate to a1 or shell pane 2 BEFORE release/click/submit.
      composeSendBtn.dispatchEvent(
        Object.assign(new FakeEvent("pointerdown", { bubbles: true, cancelable: true }), {
          pointerId: 141,
          pointerType: "touch",
          isPrimary: true,
        }),
      );
      if (targetKind === "agent") {
        selectMobileQueueItem(env, "Codex", "mobile-tab-agents");
        assert.equal(composeInput.value, "unsent draft for agent", "R14-H1A: a1 draft restored on explicit switch");
      } else {
        selectMobileQueueItem(env, "pane 2", "mobile-tab-panes");
      }
      ws.sent.length = 0;

      // Deliver remaining events of the original d1 Send gesture.
      env.window.dispatchEvent(
        Object.assign(new FakeEvent("pointerup", { bubbles: true, cancelable: true }), {
          pointerId: 141,
          pointerType: "touch",
        }),
      );
      const staleClick = new FakeEvent("click", { bubbles: true, cancelable: true });
      composeSendBtn.dispatchEvent(staleClick);
      assert.equal(
        staleClick.defaultPrevented,
        true,
        `R14-H1A (${targetKind}): stale Send click after explicit navigation must be prevented`,
      );
      composeForm.dispatchEvent(new FakeEvent("submit", { bubbles: true, cancelable: true }));
      const leaked = env.decodedFrames(ws).filter(
        (f) => f.kind === BROWSER_PANE_INPUT ||
          (f.kind === BROWSER_AGENT_ACTION &&
            (f.json?.action === "injectPrompt" || f.json?.action === "sendInput")) ||
          (f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "nudge"),
      );
      assert.equal(
        leaked.length,
        0,
        `R14-H1A (${targetKind}): explicit switch during held Send must emit ZERO input frames (got ${JSON.stringify(leaked)})`,
      );
      if (targetKind === "agent") {
        assert.equal(composeInput.value, "unsent draft for agent", "R14-H1A: unsent draft on a1 must survive blocked stale Send");
      }

      // Fresh intentional Send activation on the new destination works cleanly.
      ws.sent.length = 0;
      composeSendBtn.dispatchEvent(
        Object.assign(new FakeEvent("pointerdown", { bubbles: true, cancelable: true }), {
          pointerId: 142,
          pointerType: "touch",
          isPrimary: true,
        }),
      );
      env.window.dispatchEvent(
        Object.assign(new FakeEvent("pointerup", { bubbles: true, cancelable: true }), {
          pointerId: 142,
          pointerType: "touch",
        }),
      );
      const freshClick = new FakeEvent("click", { bubbles: true, cancelable: true });
      composeSendBtn.dispatchEvent(freshClick);
      assert.equal(freshClick.defaultPrevented, false, `R14-H1A (${targetKind}): fresh intentional Send must proceed`);
      composeForm.dispatchEvent(new FakeEvent("submit", { bubbles: true, cancelable: true }));
      if (targetKind === "agent") {
        const sentPrompt = env.decodedFrames(ws).find(
          (f) => f.kind === BROWSER_AGENT_ACTION && f.json?.action === "injectPrompt",
        );
        assert.ok(sentPrompt && sentPrompt.json.sessionId === "a1" && sentPrompt.json.initialPrompt === "unsent draft for agent");
      } else {
        const sentRaw = env.decodedFrames(ws).find((f) => f.kind === BROWSER_PANE_INPUT);
        assert.ok(sentRaw, "R14-H1A (shell): fresh intentional Send must emit raw pane input ('4')");
      }
    } finally {
      env.cleanup();
    }
  }

  // ---------------------------------------------------------------------------
  // 2. R14-H1B: Automatic handoff while Send is held + composer refocus (and
  //    input) BEFORE stale click MUST still cancel the stale activation!
  // ---------------------------------------------------------------------------
  for (const interveningEvent of ["focus", "focus+input"]) {
    const env = createBrowserEnv(MOBILE_HTML);
    try {
      vm.runInContext(MOBILE_JS, env.ctx);
      await new Promise((resolve) => setImmediate(resolve));
      const ws = env.sockets[0];
      ws.simulateOpen();
      const composeForm = env.document.getElementById("mobile-compose-form");
      const composeInput = env.document.getElementById("mobile-compose-input");
      const composeSendBtn = env.document.getElementById("mobile-compose-send");

      const statusForHandoff = (withA1) => JSON.stringify({
        type: "parent.status",
        trayKey: "anonymous:1",
        trayLabel: "tray 1",
        overlay: "none",
        paneView: { focusedPane: "1" },
        agentQueue: {
          sidePaneOpen: true,
          openDiscussionId: "d1",
          sessions: [
            { kind: "discussion", id: "d1", topic: "R14-H1B", state: "needs_action", stateLabel: "Action", summaryRevision: 2 },
            ...(withA1
              ? [{ kind: "agent", id: "a1", provider: "codex", providerLabel: "Codex", trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "1", state: "working", stateLabel: "Working" }]
              : []),
          ],
        },
        panes: [{ trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "1", agentSessionId: withA1 ? "a1" : "", busy: withA1, focused: true, activeTray: true }],
      });
      ws.simulateFrame(BRIDGE_PARENT_STATUS, statusForHandoff(false));
      selectMobileQueueItem(env, "R14-H1B", "mobile-tab-agents");
      ws.simulateFrame(
        BRIDGE_UI_EVENT,
        JSON.stringify({
          event: "discussionDetail",
          discussion: makeDetail({ id: "d1", topic: "R14-H1B", summaryRevision: 2, handoffEligible: true }),
        }),
      );
      findButtonByText(env.document.getElementById("mobile-discussion-bar"), "Hand off").click();
      env.document.getElementById("mobile-handoff-submit-btn").click();
      const hoReq = env.decodedFrames(ws).find(
        (f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "handoff",
      );
      assert.ok(hoReq);
      composeInput.value = "message intended for d1";
      composeInput.dispatchEvent(new FakeEvent("input"));

      composeSendBtn.dispatchEvent(
        Object.assign(new FakeEvent("pointerdown", { bubbles: true, cancelable: true }), {
          pointerId: 143,
          pointerType: "touch",
          isPrimary: true,
        }),
      );

      // Automatic handoff completes while Send is held.
      ws.simulateFrame(BRIDGE_PARENT_STATUS, statusForHandoff(true));
      ws.simulateFrame(
        BRIDGE_UI_EVENT,
        JSON.stringify({
          event: "discussionHandoffResult",
          discussionId: "d1",
          requestId: hoReq.json.requestId,
          ok: true,
          sessionId: "a1",
        }),
      );
      ws.sent.length = 0;

      // Composer refocus (and optional input) arrives BEFORE stale release/click/submit.
      composeInput.focus();
      if (interveningEvent === "focus+input") {
        composeInput.dispatchEvent(new FakeEvent("input"));
      }
      env.window.dispatchEvent(
        Object.assign(new FakeEvent("pointerup", { bubbles: true, cancelable: true }), {
          pointerId: 143,
          pointerType: "touch",
        }),
      );
      const staleClick = new FakeEvent("click", { bubbles: true, cancelable: true });
      composeSendBtn.dispatchEvent(staleClick);
      assert.equal(
        staleClick.defaultPrevented,
        true,
        `R14-H1B (${interveningEvent}): composer refocus before stale click must NOT authorize stale Send`,
      );
      composeForm.dispatchEvent(new FakeEvent("submit", { bubbles: true, cancelable: true }));
      const leaked = env.decodedFrames(ws).filter(
        (f) => f.kind === BROWSER_PANE_INPUT ||
          (f.kind === BROWSER_AGENT_ACTION &&
            (f.json?.action === "injectPrompt" || f.json?.action === "sendInput")),
      );
      assert.equal(
        leaked.length,
        0,
        `R14-H1B (${interveningEvent}): must emit ZERO input frames after handoff + refocus`,
      );
    } finally {
      env.cleanup();
    }
  }

  // ---------------------------------------------------------------------------
  // 3. R14-M3: Authoritative openDiscussionId transitions ("" -> "d1" AND
  //    "d1" -> "") while local mobile destination remains d1 MUST preserve an
  //    in-progress intentional Send on d1!
  // ---------------------------------------------------------------------------
  {
    const env = createBrowserEnv(MOBILE_HTML);
    try {
      vm.runInContext(MOBILE_JS, env.ctx);
      await new Promise((resolve) => setImmediate(resolve));
      const ws = env.sockets[0];
      ws.simulateOpen();
      const composeForm = env.document.getElementById("mobile-compose-form");
      const composeInput = env.document.getElementById("mobile-compose-input");
      const composeSendBtn = env.document.getElementById("mobile-compose-send");

      const statusWithOpenDisc = (openDisc) => JSON.stringify({
        type: "parent.status",
        trayKey: "anonymous:1",
        trayLabel: "tray 1",
        overlay: "none",
        paneView: { focusedPane: "1" },
        agentQueue: {
          sidePaneOpen: Boolean(openDisc),
          openDiscussionId: openDisc,
          sessions: [
            { kind: "discussion", id: "d1", topic: "R14-M3 Topic", state: "needs_action", stateLabel: "Action", summaryRevision: 1 },
          ],
        },
        panes: [{ trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "1", busy: false, focused: true, activeTray: true }],
      });

      ws.simulateFrame(BRIDGE_PARENT_STATUS, statusWithOpenDisc(""));
      selectMobileQueueItem(env, "R14-M3 Topic", "mobile-tab-agents");
      ws.simulateFrame(
        BRIDGE_UI_EVENT,
        JSON.stringify({
          event: "discussionDetail",
          discussion: makeDetail({ id: "d1", topic: "R14-M3 Topic", summaryRevision: 1 }),
        }),
      );
      composeInput.value = "intentional nudge across open-state transitions";
      composeInput.dispatchEvent(new FakeEvent("input"));
      ws.sent.length = 0;

      composeSendBtn.dispatchEvent(
        Object.assign(new FakeEvent("pointerdown", { bubbles: true, cancelable: true }), {
          pointerId: 144,
          pointerType: "touch",
          isPrimary: true,
        }),
      );
      // Authoritative openDiscussionId transitions "" -> "d1" -> "" mid-Send while local view stays d1.
      ws.simulateFrame(BRIDGE_PARENT_STATUS, statusWithOpenDisc("d1"));
      ws.simulateFrame(BRIDGE_PARENT_STATUS, statusWithOpenDisc(""));
      ws.simulateFrame(BRIDGE_UI_EVENT, JSON.stringify({ event: "openDiscussion", discussionId: "d1" }));

      env.window.dispatchEvent(
        Object.assign(new FakeEvent("pointerup", { bubbles: true, cancelable: true }), {
          pointerId: 144,
          pointerType: "touch",
        }),
      );
      const clickEvt = new FakeEvent("click", { bubbles: true, cancelable: true });
      composeSendBtn.dispatchEvent(clickEvt);
      assert.equal(
        clickEvt.defaultPrevented,
        false,
        "R14-M3: openDiscussionId transitions while local destination stays d1 must NOT cancel Send",
      );
      composeForm.dispatchEvent(new FakeEvent("submit", { bubbles: true, cancelable: true }));
      const nudges = env.decodedFrames(ws).filter(
        (f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "nudge",
      );
      assert.equal(nudges.length, 1, "R14-M3: intentional nudge must be submitted cleanly");
      assert.equal(nudges[0].json.message, "intentional nudge across open-state transitions");
    } finally {
      env.cleanup();
    }
  }

  // ---------------------------------------------------------------------------
  // 4. R14-M1: Both Desktop & Mobile MUST reject option continuations that
  //    mutate question/recommendation text OR alter declared totalOptions
  //    (tested directly against real C++ header_then_option serializer output!).
  // ---------------------------------------------------------------------------
  if (wireDumper) {
    const meta = dumpWireJson(["meta", "header_then_option"]);
    const realDetailEvent = dumpWireJson(["detail", "header_then_option"]);
    for (const isMobile of [false, true]) {
      for (const mutationMode of ["rewrite_question_at_offset", "rewrite_question_at_option_start", "shrink_total_options"]) {
        const env = createBrowserEnv(isMobile ? MOBILE_HTML : BROWSER_HTML);
        try {
          if (isMobile) {
            vm.runInContext(MOBILE_JS, env.ctx);
          } else {
            vm.runInContext(BROWSER_DISCUSSION_JS, env.ctx);
            vm.runInContext(BROWSER_CLIENT_JS, env.ctx);
          }
          await new Promise((resolve) => setImmediate(resolve));
          const ws = env.sockets[0];
          ws.simulateOpen();
          ws.simulateFrame(
            BRIDGE_PARENT_STATUS,
            JSON.stringify({
              type: "parent.status",
              trayKey: "anonymous:1",
              trayLabel: "tray 1",
              overlay: "none",
              paneView: { focusedPane: "1" },
              agentQueue: {
                sidePaneOpen: true,
                openDiscussionId: meta.discussionId,
                sessions: [
                  {
                    kind: "discussion",
                    id: meta.discussionId,
                    topic: "R14-M1 Real Wire",
                    state: "needs_action",
                    stateLabel: "Action",
                    summaryRevision: meta.summaryRevision,
                  },
                ],
              },
              panes: [{ trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "1", busy: false, focused: true, activeTray: true }],
            }),
          );
          if (isMobile) {
            selectMobileQueueItem(env, "R14-M1 Real Wire", "mobile-tab-agents");
          }
          ws.simulateFrame(BRIDGE_UI_EVENT, JSON.stringify(realDetailEvent));
          const bodyRoot = env.document.getElementById(isMobile ? "mobile-discussion-body" : "discussion-body");

          let rejected = false;
          for (let step = 0; step < 15; ++step) {
            const loadBtn = findAll(bodyRoot, (el) => el.tagName === "BUTTON").find(
              (b) => /^Load (full|more|remaining)/.test(b.textContent || ""),
            );
            assert.ok(loadBtn, `R14-M1 (${isMobile ? "Mobile" : "Desktop"} ${mutationMode}): expected Load button at step ${step}`);
            ws.sent.length = 0;
            loadBtn.click();
            const reqFrame = env.decodedFrames(ws).find(
              (f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "loadDecisions",
            );
            assert.ok(reqFrame);
            const req = reqFrame.json;
            const pageEvt = dumpWireJson([
              "page",
              "header_then_option",
              String(req.requestId || ""),
              String(req.fromIndex ?? 0),
              String(req.fromOptionIndex ?? 0),
              String(req.fromField ?? ""),
              String(req.fromByteOffset ?? 0),
              String(req.summaryRevision ?? 0),
            ]);

            let mutatedThisPage = false;
            if (mutationMode === "rewrite_question_at_option_start" &&
                req.fromField === "option" && Number(req.fromByteOffset || 0) === 0) {
              pageEvt.decisions[0].question = "INJECTED QUESTION AT OPTION START";
              mutatedThisPage = true;
            } else if (mutationMode === "rewrite_question_at_offset" &&
                req.fromField === "option" && Number(req.fromByteOffset || 0) > 0) {
              pageEvt.decisions[0].question = "REWRITTEN QUESTION AT BYTE OFFSET";
              mutatedThisPage = true;
            } else if (mutationMode === "shrink_total_options" &&
                req.fromField === "option" && Number(req.fromByteOffset || 0) > 0) {
              // Real header_then_option has 2 options; shrink declared totalOptions from 2 to 1.
              assert.equal(Number(pageEvt.decisions[0].totalOptions), 2);
              pageEvt.decisions[0].totalOptions = 1;
              pageEvt.decisions[0].optionsTruncated = false;
              pageEvt.hasMore = false;
              pageEvt.nextIndex = 1;
              pageEvt.nextOptionIndex = 0;
              pageEvt.nextField = "";
              pageEvt.nextByteOffset = 0;
              mutatedThisPage = true;
            }

            ws.sent.length = 0;
            ws.simulateFrame(BRIDGE_UI_EVENT, JSON.stringify(pageEvt));
            if (mutatedThisPage) {
              const refreshed = env.decodedFrames(ws).some(
                (f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "refreshDetail",
              );
              assert.ok(
                refreshed,
                `R14-M1 (${isMobile ? "Mobile" : "Desktop"} ${mutationMode}): mutated continuation must trigger refreshDetail`,
              );
              assert.ok(
                !(bodyRoot.textContent || "").includes("REWRITTEN QUESTION") &&
                !(bodyRoot.textContent || "").includes("INJECTED QUESTION"),
                `R14-M1 (${isMobile ? "Mobile" : "Desktop"} ${mutationMode}): mutated question must never render`,
              );
              const optBtnClass = isMobile ? "m-disc-opt-btn" : "disc-option-pill";
              const enabledOptBtns = findAll(bodyRoot, (el) => el.tagName === "BUTTON").filter(
                (b) => !b.disabled &&
                  b.classList.contains(optBtnClass) &&
                  b.textContent !== "Answer in nudge" &&
                  b.textContent !== "Marked answered",
              );
              assert.equal(
                enabledOptBtns.length,
                0,
                `R14-M1 (${isMobile ? "Mobile" : "Desktop"} ${mutationMode}): decision options must stay disabled after inconsistent continuation`,
              );
              rejected = true;
              break;
            }
          }
          assert.ok(
            rejected,
            `R14-M1 (${isMobile ? "Mobile" : "Desktop"} ${mutationMode}): test must exercise mutated continuation page`,
          );
        } finally {
          env.cleanup();
        }
      }
    }
  }
}

async function testDesktopAndMobileRound15Hardening() {
  const BROWSER_AGENT_ACTION = "B";
  const findAll = (root, pred) => {
    const out = [];
    const visit = (node) => {
      if (!node) {
        return;
      }
      if (pred(node)) {
        out.push(node);
      }
      for (const child of (node.children || [])) {
        visit(child);
      }
    };
    visit(root);
    return out;
  };

  // ---------------------------------------------------------------------------
  // 1. R15-H1: Overlapping mixed-input Send activations (touch pointer 141 +
  //    primary mouse pointer 1) in BOTH orderings across BOTH agent a1 and
  //    shell pane 2 MUST preserve stale touch cancellation and NEVER authorize
  //    the stale touch click or emit unintended drafts / extra "\r"!
  // ---------------------------------------------------------------------------
  for (const targetKind of ["agent", "shell"]) {
    for (const ordering of ["stale_release_while_mouse_held", "mouse_completes_before_stale_release"]) {
      for (const withExplicitPointerIdOnClick of [true, false]) {
        const env = createBrowserEnv(MOBILE_HTML);
        try {
          vm.runInContext(MOBILE_JS, env.ctx);
          await new Promise((resolve) => setImmediate(resolve));
          const ws = env.sockets[0];
          ws.simulateOpen();
          const composeForm = env.document.getElementById("mobile-compose-form");
          const composeInput = env.document.getElementById("mobile-compose-input");
          const composeSendBtn = env.document.getElementById("mobile-compose-send");

          ws.simulateFrame(
            BRIDGE_PARENT_STATUS,
            JSON.stringify({
              type: "parent.status",
              trayKey: "anonymous:1",
              trayLabel: "tray 1",
              overlay: "none",
              paneView: { focusedPane: "1" },
              agentQueue: {
                sidePaneOpen: false,
                openDiscussionId: "",
                sessions: [
                  {
                    kind: "agent",
                    id: "a1",
                    provider: "codex",
                    providerLabel: "Codex",
                    trayKey: "anonymous:1",
                    trayLabel: "tray 1",
                    paneId: "1",
                    state: "idle",
                    stateLabel: "Idle",
                    promptSnippet: "Existing agent",
                  },
                  {
                    kind: "discussion",
                    id: "d1",
                    topic: "R15-H1 Topic",
                    state: "needs_action",
                    stateLabel: "Action",
                    summaryRevision: 1,
                  },
                ],
              },
              panes: [
                { trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "1", agentSessionId: "a1", busy: true, focused: true, activeTray: true },
                { trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "2", busy: false, focused: false, activeTray: true },
              ],
            }),
          );

          // 1. Save draft "saved" on destination (agent a1 or shell pane 2).
          if (targetKind === "agent") {
            selectMobileQueueItem(env, "Codex", "mobile-tab-agents");
          } else {
            selectMobileQueueItem(env, "pane 2", "mobile-tab-panes");
          }
          composeInput.value = "saved";
          composeInput.dispatchEvent(new FakeEvent("input"));

          // 2. Select discussion d1 and hold Send using touch pointer 141.
          selectMobileQueueItem(env, "R15-H1 Topic", "mobile-tab-agents");
          ws.simulateFrame(
            BRIDGE_UI_EVENT,
            JSON.stringify({
              event: "discussionDetail",
              discussion: makeDetail({ id: "d1", topic: "R15-H1 Topic", summaryRevision: 1 }),
            }),
          );
          composeInput.value = "d1 draft";
          composeInput.dispatchEvent(new FakeEvent("input"));
          composeSendBtn.dispatchEvent(
            Object.assign(new FakeEvent("pointerdown", { bubbles: true, cancelable: true }), {
              pointerId: 141,
              pointerType: "touch",
              isPrimary: true,
            }),
          );

          // 3. Explicitly select the saved destination while touch pointer 141 is held.
          if (targetKind === "agent") {
            selectMobileQueueItem(env, "Codex", "mobile-tab-agents");
          } else {
            selectMobileQueueItem(env, "pane 2", "mobile-tab-panes");
          }
          assert.equal(composeInput.value, "saved");
          ws.sent.length = 0;

          // 4. Press Send with primary mouse pointer 1 on the new destination.
          composeSendBtn.dispatchEvent(
            Object.assign(new FakeEvent("pointerdown", { bubbles: true, cancelable: true }), {
              pointerId: 1,
              pointerType: "mouse",
              button: 0,
              isPrimary: true,
            }),
          );

          const makeClick = (ptrId, ptrType) => (
            withExplicitPointerIdOnClick
              ? Object.assign(new FakeEvent("click", { bubbles: true, cancelable: true }), {
                  pointerId: ptrId,
                  pointerType: ptrType,
                })
              : new FakeEvent("click", { bubbles: true, cancelable: true })
          );
          const countSentInputs = () => env.decodedFrames(ws).filter(
            (f) => f.kind === BROWSER_PANE_INPUT ||
              (f.kind === BROWSER_AGENT_ACTION &&
                (f.json?.action === "injectPrompt" || f.json?.action === "sendInput")),
          );

          if (ordering === "stale_release_while_mouse_held") {
            // Deliver stale touch pointer 141 release + click + submit while mouse 1 is still held.
            env.window.dispatchEvent(
              Object.assign(new FakeEvent("pointerup", { bubbles: true, cancelable: true }), {
                pointerId: 141,
                pointerType: "touch",
              }),
            );
            const staleClick = makeClick(141, "touch");
            composeSendBtn.dispatchEvent(staleClick);
            assert.equal(
              staleClick.defaultPrevented,
              true,
              `R15-H1 (${targetKind} ${ordering} ptr=${withExplicitPointerIdOnClick}): stale touch click must be prevented`,
            );
            composeForm.dispatchEvent(new FakeEvent("submit", { bubbles: true, cancelable: true }));
            assert.equal(
              countSentInputs().length,
              0,
              `R15-H1 (${targetKind} ${ordering} ptr=${withExplicitPointerIdOnClick}): stale touch must emit ZERO frames`,
            );
            assert.equal(composeInput.value, "saved");

            // Now complete the fresh mouse 1 activation cleanly -> MUST submit "saved" once.
            ws.sent.length = 0;
            env.window.dispatchEvent(
              Object.assign(new FakeEvent("pointerup", { bubbles: true, cancelable: true }), {
                pointerId: 1,
                pointerType: "mouse",
              }),
            );
            const freshClick = makeClick(1, "mouse");
            composeSendBtn.dispatchEvent(freshClick);
            assert.equal(freshClick.defaultPrevented, false);
            composeForm.dispatchEvent(new FakeEvent("submit", { bubbles: true, cancelable: true }));
            const sentAfterFresh = countSentInputs();
            assert.equal(sentAfterFresh.length, 1);
          } else {
            // Variation 2: Complete fresh mouse 1 activation FIRST while touch 141 is still held.
            env.window.dispatchEvent(
              Object.assign(new FakeEvent("pointerup", { bubbles: true, cancelable: true }), {
                pointerId: 1,
                pointerType: "mouse",
              }),
            );
            const freshClick = makeClick(1, "mouse");
            composeSendBtn.dispatchEvent(freshClick);
            assert.equal(
              freshClick.defaultPrevented,
              false,
              `R15-H1 (${targetKind} ${ordering} ptr=${withExplicitPointerIdOnClick}): fresh mouse click must proceed`,
            );
            composeForm.dispatchEvent(new FakeEvent("submit", { bubbles: true, cancelable: true }));
            assert.equal(countSentInputs().length, 1);

            // Now release stale touch 141 -> MUST be prevented and emit ZERO extra "\r"!
            ws.sent.length = 0;
            env.window.dispatchEvent(
              Object.assign(new FakeEvent("pointerup", { bubbles: true, cancelable: true }), {
                pointerId: 141,
                pointerType: "touch",
              }),
            );
            const staleClick = makeClick(141, "touch");
            composeSendBtn.dispatchEvent(staleClick);
            assert.equal(
              staleClick.defaultPrevented,
              true,
              `R15-H1 (${targetKind} ${ordering} ptr=${withExplicitPointerIdOnClick}): trailing stale touch click must be prevented`,
            );
            composeForm.dispatchEvent(new FakeEvent("submit", { bubbles: true, cancelable: true }));
            assert.equal(
              countSentInputs().length,
              0,
              `R15-H1 (${targetKind} ${ordering} ptr=${withExplicitPointerIdOnClick}): trailing stale touch must emit ZERO extra frames`,
            );
          }
        } finally {
          env.cleanup();
        }
      }
    }
  }

  // ---------------------------------------------------------------------------
  // 2. R15-M1 + R15-L1: Both Desktop & Mobile MUST reject:
  //    (a) whole-option rewind overwriting completed option 0,
  //    (b) page 1 contradicting an exact untruncated preview question, and
  //    (c) page 1 reducing an option-elided preview's declared totalOptions,
  //    verified with real option classes (`disc-option-pill` / `m-disc-opt-btn`)
  //    AND an explicit positive control proving the selector matches 2 options!
  // ---------------------------------------------------------------------------
  if (wireDumper) {
    const meta = dumpWireJson(["meta", "header_then_option"]);
    const realDetailEvent = dumpWireJson(["detail", "header_then_option"]);
    for (const isMobile of [false, true]) {
      const optBtnClass = isMobile ? "m-disc-opt-btn" : "disc-option-pill";
      const findEnabledOptions = (bodyRoot) => findAll(bodyRoot, (el) => el.tagName === "BUTTON").filter(
        (b) => !b.disabled &&
          b.classList.contains(optBtnClass) &&
          b.textContent !== "Answer in nudge" &&
          b.textContent !== "Marked answered",
      );

      for (const mode of [
        "positive_control",
        "rewind_replace_option0",
        "page1_contradicts_preview_question",
        "page1_reduces_preview_total_options",
      ]) {
        const env = createBrowserEnv(isMobile ? MOBILE_HTML : BROWSER_HTML);
        try {
          if (isMobile) {
            vm.runInContext(MOBILE_JS, env.ctx);
          } else {
            vm.runInContext(BROWSER_DISCUSSION_JS, env.ctx);
            vm.runInContext(BROWSER_CLIENT_JS, env.ctx);
          }
          await new Promise((resolve) => setImmediate(resolve));
          const ws = env.sockets[0];
          ws.simulateOpen();
          ws.simulateFrame(
            BRIDGE_PARENT_STATUS,
            JSON.stringify({
              type: "parent.status",
              trayKey: "anonymous:1",
              trayLabel: "tray 1",
              overlay: "none",
              paneView: { focusedPane: "1" },
              agentQueue: {
                sidePaneOpen: true,
                openDiscussionId: meta.discussionId,
                sessions: [
                  {
                    kind: "discussion",
                    id: meta.discussionId,
                    topic: "R15-M1 Real Wire",
                    state: "needs_action",
                    stateLabel: "Action",
                    summaryRevision: meta.summaryRevision,
                  },
                ],
              },
              panes: [{ trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "1", busy: false, focused: true, activeTray: true }],
            }),
          );
          if (isMobile) {
            selectMobileQueueItem(env, "R15-M1 Real Wire", "mobile-tab-agents");
          }
          // Verify real header_then_option preview has exact question (!textTruncated) and
          // option-elided totalOptions === 2 so our preview-baseline tests exercise real wire shapes.
          const previewClone = JSON.parse(JSON.stringify(realDetailEvent));
          assert.equal(Boolean(previewClone.discussion.batchedUserDecisions[0].textTruncated), false);
          assert.equal(Number(previewClone.discussion.batchedUserDecisions[0].totalOptions), 2);
          ws.simulateFrame(BRIDGE_UI_EVENT, JSON.stringify(previewClone));
          const bodyRoot = env.document.getElementById(isMobile ? "mobile-discussion-body" : "discussion-body");

          let observedOpt0Token = "";
          let rejected = false;
          for (let step = 0; step < 15; ++step) {
            const loadBtn = findAll(bodyRoot, (el) => el.tagName === "BUTTON").find(
              (b) => /^Load (full|more|remaining)/.test(b.textContent || ""),
            );
            if (!loadBtn) {
              break;
            }
            ws.sent.length = 0;
            loadBtn.click();
            const reqFrame = env.decodedFrames(ws).find(
              (f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "loadDecisions",
            );
            assert.ok(reqFrame);
            const req = reqFrame.json;
            const pageEvt = dumpWireJson([
              "page",
              "header_then_option",
              String(req.requestId || ""),
              String(req.fromIndex ?? 0),
              String(req.fromOptionIndex ?? 0),
              String(req.fromField ?? ""),
              String(req.fromByteOffset ?? 0),
              String(req.summaryRevision ?? 0),
            ]);
            if (pageEvt.decisions?.[0]?.optionTokens?.[0] && Number(req.fromOptionIndex || 0) === 0) {
              observedOpt0Token = pageEvt.decisions[0].optionTokens[0];
            }

            let mutatedThisPage = false;
            if (mode === "rewind_replace_option0" &&
                !req.fromField && Number(req.fromOptionIndex || 0) === 1) {
              assert.ok(observedOpt0Token, "must have captured real option 0 token");
              const genuineOpt1 = pageEvt.decisions[0].options[0];
              const genuineTok1 = pageEvt.decisions[0].optionTokens[0];
              pageEvt.decisions[0].optionStartIndex = 0;
              pageEvt.decisions[0].options = ["REPLACEMENT", genuineOpt1];
              pageEvt.decisions[0].optionTokens = [observedOpt0Token, genuineTok1];
              mutatedThisPage = true;
            } else if (mode === "page1_contradicts_preview_question" && step === 0) {
              pageEvt.decisions[0].question = "CONTRADICTED PREVIEW QUESTION";
              mutatedThisPage = true;
            } else if (mode === "page1_reduces_preview_total_options" && step === 0) {
              pageEvt.decisions[0].totalOptions = 1;
              pageEvt.decisions[0].options = ["ONLY ONE"];
              pageEvt.decisions[0].optionTokens = ["1111111111111111"];
              pageEvt.decisions[0].optionsTruncated = false;
              pageEvt.hasMore = false;
              pageEvt.nextIndex = 1;
              pageEvt.nextOptionIndex = 0;
              pageEvt.nextField = "";
              pageEvt.nextByteOffset = 0;
              mutatedThisPage = true;
            }

            ws.sent.length = 0;
            ws.simulateFrame(BRIDGE_UI_EVENT, JSON.stringify(pageEvt));
            if (mutatedThisPage) {
              const refreshed = env.decodedFrames(ws).some(
                (f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "refreshDetail",
              );
              assert.ok(
                refreshed,
                `R15-M1 (${isMobile ? "Mobile" : "Desktop"} ${mode}): must trigger refreshDetail`,
              );
              assert.ok(
                !(bodyRoot.textContent || "").includes("REPLACEMENT") &&
                !(bodyRoot.textContent || "").includes("CONTRADICTED PREVIEW QUESTION"),
                `R15-M1 (${isMobile ? "Mobile" : "Desktop"} ${mode}): mutated text must never render`,
              );
              assert.equal(
                findEnabledOptions(bodyRoot).length,
                0,
                `R15-M1 (${isMobile ? "Mobile" : "Desktop"} ${mode}): real ${optBtnClass} buttons must stay disabled`,
              );
              rejected = true;
              break;
            }
          }

          if (mode === "positive_control") {
            // R15-L1 positive control: proves our optBtnClass selector finds both genuine options!
            assert.equal(
              findEnabledOptions(bodyRoot).length,
              2,
              `R15-L1 positive control (${isMobile ? "Mobile" : "Desktop"}): expected 2 enabled ${optBtnClass} buttons`,
            );
          } else {
            assert.ok(
              rejected,
              `R15-M1 (${isMobile ? "Mobile" : "Desktop"} ${mode}): test must exercise mutated page`,
            );
          }
        } finally {
          env.cleanup();
        }
      }
    }
  }
}

async function testDesktopAndMobileSlice3CodingReviewUi() {
  for (const isMobile of [false, true]) {
    const env = createBrowserEnv(isMobile ? MOBILE_HTML : BROWSER_HTML);
    try {
      if (isMobile) {
        vm.runInContext(MOBILE_JS, env.ctx);
      } else {
        vm.runInContext(BROWSER_DISCUSSION_JS, env.ctx);
        vm.runInContext(BROWSER_CLIENT_JS, env.ctx);
      }
      await new Promise((resolve) => setImmediate(resolve));
      const ws = env.sockets[0];
      ws.simulateOpen();
      ws.simulateFrame(
        BRIDGE_PARENT_STATUS,
        JSON.stringify({
          type: "parent.status",
          trayKey: "worktree:/tmp/repo",
          trayLabel: "repo",
          overlay: "none",
          paneView: { focusedPane: "1" },
          agentQueue: {
            sidePaneOpen: true,
            openDiscussionId: "disc-s3",
            sessions: [
              {
                kind: "discussion",
                id: "disc-s3",
                topic: "Slice 3 Diff Review",
                state: "idle",
                stateLabel: "Idle",
                summaryRevision: 5,
              },
            ],
          },
          panes: [
            {
              trayKey: "worktree:/tmp/repo",
              trayLabel: "repo",
              paneId: "1",
              busy: false,
              focused: true,
              activeTray: true,
            },
          ],
        }),
      );
      if (isMobile) {
        selectMobileQueueItem(env, "Slice 3 Diff Review", "mobile-tab-agents");
      }

      const makeDetail = (checkpoint) => ({
        event: "discussionDetail",
        discussion: {
          id: "disc-s3",
          topic: "Slice 3 Diff Review",
          trayKey: "worktree:/tmp/repo",
          trayLabel: "repo",
          workspacePath: "/tmp/repo",
          isGitRepository: true,
          state: "idle",
          stateLabel: "Idle",
          resolutionStatus: "verified",
          resolutionLabel: "Verified",
          summaryRevision: 5,
          lastSeenSummaryRevision: 5,
          turnCount: 2,
          burstNumber: 1,
          participants: [
            { wire: "antigravity", label: "Agy" },
            { wire: "codex", label: "Codex" },
          ],
          boundImplementerSessionId: "agent-5",
          boundImplementerProvider: "codex",
          boundImplementerProviderLabel: "Codex",
          hasLiveImplementer: true,
          currentBrief: "Ship clean parser fix.",
          canReviewDiff: true,
          activeReviewCheckpoint: checkpoint,
        },
      });

      ws.simulateFrame(
        BRIDGE_UI_EVENT,
        JSON.stringify(
          makeDetail({
            id: "chk-1",
            passNumber: 1,
            burstTurnsCompleted: 1,
            implementerSessionId: "agent-5",
            implementerProvider: "codex",
            implementerProviderLabel: "Codex",
            reviewerProvider: "antigravity",
            reviewerProviderLabel: "Agy",
            status: "findingsReady",
            statusLabel: "Findings ready",
            baseCommit: "1111222233334444",
            headCommit: "aaaabbbbccccdddd",
            snapshotIncomplete: true,
            incompleteReasons: ["skipped sensitive untracked file .env"],
            reviewerSummary: "Found null dereference in parser.",
            findings: [
              {
                findingId: "f1",
                resolutionRevision: 1,
                title: "Null check missing",
                proposedResolution: "Guard pointer before access",
                consensus: "controversial",
                consensusLabel: "Controversial",
                stances: [
                  {
                    provider: "antigravity",
                    providerLabel: "Agy",
                    stance: "support",
                    stanceLabel: "Support",
                    rationale: "Can crash on empty input",
                    passNumber: 1,
                  },
                  {
                    provider: "codex",
                    providerLabel: "Codex",
                    stance: "dissent",
                    stanceLabel: "Dissent",
                    rationale: "Caller checks",
                    passNumber: 1,
                  },
                ],
              },
              {
                findingId: "f2",
                resolutionRevision: 1,
                title: "Add unit test",
                proposedResolution: "Cover empty input case",
                consensus: "agreed",
                consensusLabel: "Agreed",
                stances: [
                  {
                    provider: "antigravity",
                    providerLabel: "Agy",
                    stance: "support",
                    stanceLabel: "Support",
                    rationale: "Prevents regression",
                    passNumber: 1,
                  },
                ],
              },
            ],
            implementerReplies: [
              {
                passNumber: 1,
                kind: "rebuttal",
                summary: "Explained caller invariant",
                testsRun: ["bazel test //src/parser:all"],
              },
            ],
            canSendToImplementer: true,
          }),
        ),
      );

      const barRoot = env.document.getElementById(
        isMobile ? "mobile-discussion-bar" : "discussion-header-actions",
      );
      const bodyRoot = env.document.getElementById(
        isMobile ? "mobile-discussion-body" : "discussion-body",
      );
      const bodyText = bodyRoot.textContent || "";
      assert.ok(bodyText.includes("Coding Review Checkpoint"), `${isMobile ? "Mobile" : "Desktop"}: review card missing`);
      assert.ok(bodyText.includes("Incomplete snapshot"), `${isMobile ? "Mobile" : "Desktop"}: incomplete warning missing`);
      assert.ok(bodyText.includes("Controversial"), `${isMobile ? "Mobile" : "Desktop"}: Controversial label missing`);
      assert.ok(bodyText.includes("Agreed"), `${isMobile ? "Mobile" : "Desktop"}: Agreed label missing`);
      assert.ok(bodyText.includes("f1@r1"), `${isMobile ? "Mobile" : "Desktop"}: finding revision missing`);
      assert.ok(bodyText.includes("bazel test //src/parser:all"), `${isMobile ? "Mobile" : "Desktop"}: reply test info missing`);

      // Click Review diff button -> emits reviewDiff action.
      ws.sent.length = 0;
      const reviewBtn = barRoot.querySelectorAll("button").find(
        (b) => b.textContent === "Review diff",
      );
      assert.ok(reviewBtn && !reviewBtn.disabled, `${isMobile ? "Mobile" : "Desktop"}: enabled Review diff button expected`);
      reviewBtn.dispatchEvent(new FakeEvent("click", { bubbles: true, cancelable: true }));
      const reviewAction = env.decodedFrames(ws).find(
        (f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "reviewDiff",
      );
      assert.ok(reviewAction, `${isMobile ? "Mobile" : "Desktop"}: Review diff must send reviewDiff action`);
      assert.equal(reviewAction.json.discussionId, "disc-s3");

      // Click deliberate Send to implementer button -> emits sendReviewFindings with exact checkpoint/pass.
      ws.sent.length = 0;
      const sendBtn = bodyRoot.querySelectorAll("button").find(
        (b) => b.textContent === "Send to implementer",
      );
      assert.ok(sendBtn && !sendBtn.disabled, `${isMobile ? "Mobile" : "Desktop"}: Send to implementer button expected`);
      sendBtn.dispatchEvent(new FakeEvent("click", { bubbles: true, cancelable: true }));
      const sendAction = env.decodedFrames(ws).find(
        (f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "sendReviewFindings",
      );
      assert.ok(sendAction, `${isMobile ? "Mobile" : "Desktop"}: Send to implementer must send sendReviewFindings action`);
      assert.equal(sendAction.json.discussionId, "disc-s3");
      assert.equal(sendAction.json.checkpointId, "chk-1");
      assert.equal(sendAction.json.passNumber, 1);

      // When checkpoint is stale, Send to implementer must NOT render and stale notice must appear.
      ws.simulateFrame(
        BRIDGE_UI_EVENT,
        JSON.stringify(
          makeDetail({
            id: "chk-1",
            passNumber: 1,
            burstTurnsCompleted: 1,
            implementerSessionId: "agent-5",
            implementerProvider: "codex",
            implementerProviderLabel: "Codex",
            reviewerProvider: "antigravity",
            reviewerProviderLabel: "Agy",
            status: "stale",
            statusLabel: "Stale snapshot",
            statusNotice: "Workspace changed before findings were sent -- run Review diff again.",
            canSendToImplementer: false,
          }),
        ),
      );
      const staleSendBtn = bodyRoot.querySelectorAll("button").find(
        (b) => b.textContent === "Send to implementer",
      );
      assert.equal(staleSendBtn, undefined, `${isMobile ? "Mobile" : "Desktop"}: stale checkpoint must hide Send to implementer`);
      assert.ok(
        (bodyRoot.textContent || "").includes("Workspace changed before findings were sent"),
        `${isMobile ? "Mobile" : "Desktop"}: stale notice must be displayed`,
      );
    } finally {
      env.cleanup();
    }
  }
}

async function testDesktopSlice4QuoteIntoDiscussion() {
  const env = createBrowserEnv(BROWSER_HTML);
  try {
    vm.runInContext(BROWSER_DISCUSSION_JS, env.ctx);
    vm.runInContext(BROWSER_CLIENT_JS, env.ctx);
    await new Promise((resolve) => setImmediate(resolve));
    const ws = env.sockets[0];
    ws.simulateOpen();
    ws.simulateFrame(
      BRIDGE_PARENT_STATUS,
      JSON.stringify({
        type: "parent.status",
        trayKey: "worktree:/tmp/repo",
        trayLabel: "repo",
        overlay: "none",
        paneView: { focusedPane: "1" },
        agentQueue: {
          sidePaneOpen: true,
          openDiscussionId: "",
          activeWorkspacePath: "/tmp/repo",
          sessions: [
            {
              kind: "discussion",
              id: "disc-q1",
              topic: "Quoting Target",
              state: "idle",
              stateLabel: "Idle",
              summaryRevision: 2,
            },
          ],
        },
        panes: [
          {
            trayKey: "worktree:/tmp/repo",
            trayLabel: "repo",
            paneId: "1",
            busy: false,
            focused: true,
            activeTray: true,
          },
        ],
      }),
    );

    // 1. File Search Discuss button when NO discussion is open opens New Discussion dialog pre-seeded with quote.
    ws.simulateFrame(
      BRIDGE_UI_EVENT,
      JSON.stringify({
        event: "fileSearchResults",
        searchId: 1,
        rootDirectory: "/tmp/repo",
        totalMatches: 1,
        truncated: false,
        items: [
          {
            relativePath: "src/calc.py",
            absolutePath: "/tmp/repo/src/calc.py",
            matchCount: 1,
            firstLine: 2,
            firstSnippet: "return a / b",
          },
        ],
      }),
    );
    const discussBtn = env.document.getElementById("file-search-discuss-btn");
    assert.ok(discussBtn, "File Search panel must include #file-search-discuss-btn");
    discussBtn.click();
    const createDialog = env.document.getElementById("discussion-create-dialog");
    const createTopicInput = env.document.getElementById("discussion-create-topic");
    assert.equal(createDialog.open, true, "Discuss button with no open discussion must open create dialog");
    assert.ok(
      createTopicInput.value.includes("src/calc.py:2") &&
        createTopicInput.value.includes("```python\nreturn a / b\n```"),
      `Create dialog topic must be pre-seeded with fenced quote, got: ${createTopicInput.value}`,
    );
    createDialog.close();

    // 2. Server openDiscussion WITH quotedText/quotedSource/quotedLanguage opens discussion & inserts quote into nudge input.
    ws.simulateFrame(
      BRIDGE_UI_EVENT,
      JSON.stringify({
        event: "openDiscussion",
        discussionId: "disc-q1",
        quotedText: "if b == 0:\n    raise ValueError()",
        quotedSource: "src/calc.py:3",
        quotedLanguage: "python",
      }),
    );
    const nudgeInput = env.document.getElementById("discussion-nudge-input");
    assert.ok(
      nudgeInput.value.includes("src/calc.py:3") &&
        nudgeInput.value.includes("if b == 0:\n    raise ValueError()"),
      `openDiscussion with quotedText must insert snippet into nudge box, got: ${nudgeInput.value}`,
    );
    assert.equal(env.document.activeElement, nudgeInput, "Quoted openDiscussion must focus nudge composer");

    // 3. Clicking File Search Discuss while a discussion IS open appends the quote into the active nudge composer.
    discussBtn.click();
    assert.equal(createDialog.open, false, "Discuss button with open discussion must NOT open create dialog");
    assert.ok(
      nudgeInput.value.includes("src/calc.py:2") && nudgeInput.value.includes("src/calc.py:3"),
      `Discuss button with open discussion must append to existing nudge composer, got: ${nudgeInput.value}`,
    );
  } finally {
    env.cleanup();
  }
}

async function testDesktopAndMobileLiveTurnProgressBanner() {
  for (const isMobile of [false, true]) {
    const env = createBrowserEnv(isMobile ? MOBILE_HTML : BROWSER_HTML);
    try {
      if (isMobile) {
        vm.runInContext(MOBILE_JS, env.ctx);
      } else {
        vm.runInContext(BROWSER_DISCUSSION_JS, env.ctx);
        vm.runInContext(BROWSER_CLIENT_JS, env.ctx);
      }
      await new Promise((resolve) => setImmediate(resolve));
      const ws = env.sockets[0];
      ws.simulateOpen();
      const startedAt = Date.now() - 75000;
      ws.simulateFrame(
        BRIDGE_PARENT_STATUS,
        JSON.stringify({
          type: "parent.status",
          trayKey: "worktree:/tmp/repo",
          trayLabel: "repo",
          overlay: "none",
          paneView: { focusedPane: "1" },
          agentQueue: {
            sidePaneOpen: true,
            openDiscussionId: "disc-prog",
            sessions: [
              {
                kind: "discussion",
                id: "disc-prog",
                topic: "Live progress check",
                state: "working",
                stateLabel: "Working",
                summaryRevision: 1,
              },
            ],
          },
          panes: [
            {
              trayKey: "worktree:/tmp/repo",
              trayLabel: "repo",
              paneId: "1",
              busy: false,
              focused: true,
              activeTray: true,
            },
          ],
        }),
      );
      if (isMobile) {
        selectMobileQueueItem(env, "Live progress check", "mobile-tab-agents");
      }

      ws.simulateFrame(
        BRIDGE_UI_EVENT,
        JSON.stringify({
          event: "discussionDetail",
          discussion: {
            id: "disc-prog",
            topic: "Live progress check",
            trayKey: "worktree:/tmp/repo",
            trayLabel: "repo",
            workspacePath: "/tmp/repo",
            isGitRepository: true,
            state: "working",
            stateLabel: "Working",
            resolutionStatus: "inProgress",
            resolutionLabel: "In progress",
            burstInProgress: true,
            burstNumber: 1,
            turnCount: 0,
            summaryRevision: 1,
            activeTurnProvider: "antigravity",
            activeTurnProviderLabel: "Agy",
            activeTurnRole: "proposer",
            activeTurnStartedAtMs: String(startedAt),
            liveStepCount: 1,
            liveActivity: "view_file: discussion/discussion.h",
            liveRecentActivities: ["view_file: discussion/discussion.h"],
            liveUpdatedAtMs: String(Date.now()),
            participants: [
              { wire: "antigravity", label: "Agy" },
              { wire: "codex", label: "Codex" },
            ],
            points: [],
            batchedUserDecisions: [],
            curatedTrail: [],
            nudges: [],
          },
        }),
      );

      const banner = env.document.getElementById(
        isMobile ? "mobile-discussion-banner" : "discussion-status-banner",
      );
      assert.ok(banner && !banner.hidden, "working banner must be visible");
      assert.ok(
        banner.textContent.includes("1m ") &&
          banner.textContent.includes("1 step") &&
          banner.textContent.includes("view_file: discussion/discussion.h"),
        `Initial live banner must show elapsed time, step count, and activity; got: ${banner.textContent}`,
      );

      // Keep user draft intact across live discussionProgress updates.
      const draftEl = env.document.getElementById(
        isMobile ? "mobile-compose-input" : "discussion-nudge-input",
      );
      draftEl.value = "unsent nudge draft";

      ws.simulateFrame(
        BRIDGE_UI_EVENT,
        JSON.stringify({
          event: "discussionProgress",
          discussionId: "disc-prog",
          activeTurnStartedAtMs: String(startedAt),
          liveStepCount: 2,
          liveActivity: "run_command: rg -n poll_completed_turns",
          liveRecentActivities: [
            "view_file: discussion/discussion.h",
            "run_command: rg -n poll_completed_turns",
          ],
          liveUpdatedAtMs: String(Date.now()),
        }),
      );

      assert.ok(
        banner.textContent.includes("2 steps") &&
          banner.textContent.includes("run_command: rg -n poll_completed_turns") &&
          banner.textContent.includes("view_file: discussion/discussion.h"),
        `Updated live banner must show 2 steps, current activity, and recent trail; got: ${banner.textContent}`,
      );
      assert.equal(
        draftEl.value,
        "unsent nudge draft",
        "discussionProgress event must never disturb unsent user draft",
      );
    } finally {
      env.cleanup();
    }
  }
}

async function testDesktopAndMobileSynthesisModeUi() {
  // 1. Desktop create dialog: defaults, manager/contributor validation, Codex manager, Back-and-forth,
  //    parallel activeTurns banner, SYNTHESIZED status badge, and manager-union handoff choices.
  {
    const env = createBrowserEnv(BROWSER_HTML);
    try {
      vm.runInContext(BROWSER_DISCUSSION_JS, env.ctx);
      vm.runInContext(BROWSER_CLIENT_JS, env.ctx);
      await new Promise((resolve) => setImmediate(resolve));
      const ws = env.sockets[0];
      ws.simulateOpen();
      ws.simulateFrame(
        BRIDGE_PARENT_STATUS,
        JSON.stringify({
          type: "parent.status",
          trayKey: "anonymous:1",
          trayLabel: "tray 1",
          overlay: "none",
          agentQueue: {
            sidePaneOpen: true,
            activeWorkspacePath: "/tmp/synth-repo",
            activeWorkspaceIsGit: true,
            sessions: [],
          },
          panes: [{ trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "1", busy: false, focused: true, activeTray: true }],
        }),
      );

      const createBtn = env.document.getElementById("agent-launch-discussion");
      const createDialog = env.document.getElementById("discussion-create-dialog");
      const topicInput = env.document.getElementById("discussion-create-topic");
      const submitBtn = env.document.getElementById("discussion-create-submit");
      const modeEl = env.document.getElementById("discussion-create-mode");
      const managerEl = env.document.getElementById("discussion-create-manager");
      const contributorsEl = env.document.getElementById("discussion-create-contributors");
      const errorEl = env.document.getElementById("discussion-create-contributors-error");
      const synthFieldsEl = env.document.getElementById("discussion-create-synthesis-fields");
      const iterFieldsEl = env.document.getElementById("discussion-create-iterative-fields");

      // Default submit sends Synthesis with Agy manager and [Agy, Codex] contributors.
      createBtn.click();
      assert.equal(createDialog.open, true);
      assert.equal(synthFieldsEl.hidden, false);
      assert.equal(iterFieldsEl.hidden, true);
      assert.equal(submitBtn.disabled, false);
      topicInput.value = "Default synthesis test";
      ws.sent.length = 0;
      submitBtn.click();
      const defaultCreate = env.decodedFrames(ws).find(
        (f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "create",
      );
      assert.ok(defaultCreate, "Desktop default synthesis create must be sent");
      assert.equal(defaultCreate.json.mode, "synthesis");
      assert.equal(defaultCreate.json.managerProvider, "antigravity");
      assert.deepEqual(defaultCreate.json.participants, ["antigravity", "codex"]);

      // Reopen: switch Manager to Codex, toggle Agy off -> only Codex left -> blocked with error!
      createBtn.click();
      managerEl.querySelector('button[data-manager="codex"]').click();
      contributorsEl.querySelector('button[data-contributor="antigravity"]').click();
      assert.equal(submitBtn.disabled, true, "Only-manager contributor must disable submit");
      assert.equal(errorEl.hidden, false, "Inline validation error must be visible");
      topicInput.value = "Blocked invalid synthesis";
      ws.sent.length = 0;
      submitBtn.click();
      assert.equal(
        env.decodedFrames(ws).filter((f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "create").length,
        0,
        "Invalid synthesis selection must not send create action",
      );

      // Toggle Agy and Claude on, Codex off -> valid [antigravity, claude] with manager codex!
      contributorsEl.querySelector('button[data-contributor="antigravity"]').click();
      contributorsEl.querySelector('button[data-contributor="claude"]').click();
      contributorsEl.querySelector('button[data-contributor="codex"]').click();
      assert.equal(submitBtn.disabled, false);
      assert.equal(errorEl.hidden, true);
      topicInput.value = "Codex manager with Agy+Claude";
      ws.sent.length = 0;
      submitBtn.click();
      const codexCreate = env.decodedFrames(ws).find(
        (f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "create",
      );
      assert.ok(codexCreate);
      assert.equal(codexCreate.json.mode, "synthesis");
      assert.equal(codexCreate.json.managerProvider, "codex");
      assert.deepEqual(codexCreate.json.participants, ["antigravity", "claude"]);

      // Reopen: switch to Back-and-forth mode -> sends mode="iterative" without managerProvider.
      createBtn.click();
      modeEl.querySelector('button[data-mode="iterative"]').click();
      assert.equal(synthFieldsEl.hidden, true);
      assert.equal(iterFieldsEl.hidden, false);
      findButtonByText(
        env.document.getElementById("discussion-create-participants"),
        "Codex + Claude",
      ).click();
      topicInput.value = "Iterative mode create";
      ws.sent.length = 0;
      submitBtn.click();
      const iterCreate = env.decodedFrames(ws).find(
        (f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "create",
      );
      assert.ok(iterCreate);
      assert.equal(iterCreate.json.mode, "iterative");
      assert.equal(iterCreate.json.managerProvider, undefined);
      assert.deepEqual(iterCreate.json.participants, ["codex", "claude"]);

      // Parallel activeTurns banner + SYNTHESIZED detail + manager-union handoff dialog.
      const startedAt = Date.now() - 20000;
      ws.simulateFrame(
        BRIDGE_UI_EVENT,
        JSON.stringify({ event: "openDiscussion", discussionId: "disc-synth-1" }),
      );
      ws.simulateFrame(
        BRIDGE_UI_EVENT,
        JSON.stringify({
          event: "discussionDetail",
          discussion: {
            id: "disc-synth-1",
            topic: "Parallel fan-out banner",
            mode: "synthesis",
            modeLabel: "Synthesis",
            managerProvider: "codex",
            managerProviderLabel: "Codex",
            state: "working",
            stateLabel: "Working",
            resolutionStatus: "inProgress",
            resolutionLabel: "In progress",
            burstNumber: 1,
            burstInProgress: true,
            summaryRevision: 1,
            turnCount: 0,
            workspacePath: "/tmp/synth-repo",
            isGitRepository: true,
            participants: [
              { wire: "antigravity", label: "Agy" },
              { wire: "claude", label: "Claude" },
            ],
            activeTurns: [
              { attemptId: "1", provider: "antigravity", providerLabel: "Agy", role: "contributor", startedAtMs: String(startedAt) },
              { attemptId: "2", provider: "claude", providerLabel: "Claude", role: "contributor", startedAtMs: String(startedAt) },
            ],
            activeTurnProvider: "antigravity",
            activeTurnProviderLabel: "Agy",
            activeTurnRole: "contributor",
            activeTurnStartedAtMs: String(startedAt),
            points: [],
            decisions: [],
            nudges: [],
          },
        }),
      );
      const banner = env.document.getElementById("discussion-status-banner");
      assert.ok(
        banner.textContent.includes("Running in parallel: Agy (contributor), Claude (contributor)"),
        `Desktop banner must list parallel active turns; got: ${banner.textContent}`,
      );

      // Settle to SYNTHESIZED and verify badge, handoff eligibility, and union implementer choices.
      ws.simulateFrame(
        BRIDGE_UI_EVENT,
        JSON.stringify({
          event: "discussionDetail",
          discussion: {
            id: "disc-synth-1",
            topic: "Parallel fan-out banner",
            mode: "synthesis",
            modeLabel: "Synthesis",
            managerProvider: "codex",
            managerProviderLabel: "Codex",
            state: "unread",
            stateLabel: "Finished",
            resolutionStatus: "synthesized",
            resolutionLabel: "Synthesized",
            burstNumber: 1,
            burstInProgress: false,
            summaryRevision: 4,
            turnCount: 3,
            workspacePath: "/tmp/synth-repo",
            isGitRepository: true,
            currentBrief: "Synthesized brief ready for handoff.",
            handoffPromptPreview: "Implement synthesized brief.",
            participants: [
              { wire: "antigravity", label: "Agy" },
              { wire: "claude", label: "Claude" },
            ],
            points: [
              {
                pointId: "p1",
                revision: 1,
                title: "Design",
                recommendation: "Ship synthesis",
                consensus: "synthesized",
                consensusLabel: "Synthesized",
                stances: [{ provider: "codex", providerLabel: "Codex", stance: "support", stanceLabel: "Support", rationale: "Clean" }],
              },
            ],
            decisions: [],
            nudges: [],
          },
        }),
      );
      const headerMeta = env.document.getElementById("discussion-header-meta");
      assert.ok(headerMeta.querySelector(".disc-res-synthesized"), "Header must render disc-res-synthesized badge");
      assert.ok(headerMeta.textContent.includes("Manager: Codex"), "Header must show Manager pill");
      const handoffBtn = findButtonByText(env.document.getElementById("discussion-header-actions"), "Hand off");
      assert.ok(handoffBtn && !handoffBtn.disabled, "SYNTHESIZED discussion must be handoff-eligible");
      handoffBtn.click();
      const handoffProviders = env.document.getElementById("discussion-handoff-providers");
      const handoffLabels = Array.from(handoffProviders.querySelectorAll("button")).map((b) => b.textContent);
      assert.deepEqual(
        handoffLabels,
        ["Codex", "Agy", "Claude"],
        "Handoff choices must include unique union {managerProvider} U participants",
      );
    } finally {
      env.cleanup();
    }
  }

  // 2. Mobile create sheet, parallel activeTurns banner, SYNTHESIZED status, and manager-union handoff.
  {
    const env = createBrowserEnv(MOBILE_HTML);
    try {
      vm.runInContext(MOBILE_JS, env.ctx);
      await new Promise((resolve) => setImmediate(resolve));
      const ws = env.sockets[0];
      ws.simulateOpen();
      ws.simulateFrame(
        BRIDGE_PARENT_STATUS,
        JSON.stringify({
          type: "parent.status",
          trayKey: "anonymous:1",
          trayLabel: "tray 1",
          overlay: "none",
          agentQueue: {
            sidePaneOpen: true,
            activeWorkspacePath: "/tmp/mobile-synth",
            activeWorkspaceIsGit: true,
            sessions: [],
          },
          panes: [{ trayKey: "anonymous:1", trayLabel: "tray 1", paneId: "1", busy: false, focused: true, activeTray: true }],
        }),
      );

      env.document.getElementById("mobile-new-btn").click();
      env.document.getElementById("mobile-provider-picker").querySelector('button[data-provider="discussion"]').click();
      const launchBtn = env.document.getElementById("mobile-launch-btn");
      const promptInput = env.document.getElementById("mobile-initial-prompt");
      const managerEl = env.document.getElementById("mobile-discussion-manager");
      const contributorsEl = env.document.getElementById("mobile-discussion-contributors");
      const modeEl = env.document.getElementById("mobile-discussion-mode");

      // Select Codex manager, toggle Agy off -> disabled; enable Claude, disable Codex -> sends custom synthesis.
      managerEl.querySelector('button[data-disc-manager="codex"]').click();
      contributorsEl.querySelector('button[data-disc-contributor="antigravity"]').click();
      assert.equal(launchBtn.disabled, true, "Mobile must block only-manager contributor");
      contributorsEl.querySelector('button[data-disc-contributor="claude"]').click();
      contributorsEl.querySelector('button[data-disc-contributor="codex"]').click();
      assert.equal(launchBtn.disabled, false);
      promptInput.value = "Mobile codex synthesis";
      ws.sent.length = 0;
      launchBtn.click();
      const mobSynth = env.decodedFrames(ws).find(
        (f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "create",
      );
      assert.ok(mobSynth);
      assert.equal(mobSynth.json.mode, "synthesis");
      assert.equal(mobSynth.json.managerProvider, "codex");
      assert.deepEqual(mobSynth.json.participants, ["claude"]);

      // Reopen mobile new sheet: defaults reset to synthesis, switch to iterative -> sends mode="iterative".
      env.document.getElementById("mobile-new-btn").click();
      modeEl.querySelector('button[data-disc-mode="iterative"]').click();
      promptInput.value = "Mobile iterative";
      ws.sent.length = 0;
      launchBtn.click();
      const mobIter = env.decodedFrames(ws).find(
        (f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "create",
      );
      assert.ok(mobIter);
      assert.equal(mobIter.json.mode, "iterative");
      assert.equal(mobIter.json.managerProvider, undefined);

      // Mobile parallel activeTurns banner + SYNTHESIZED detail + manager-union handoff.
      const startedAt = Date.now() - 15000;
      ws.simulateFrame(
        BRIDGE_UI_EVENT,
        JSON.stringify({ event: "openDiscussion", discussionId: "disc-msynth" }),
      );
      ws.simulateFrame(
        BRIDGE_UI_EVENT,
        JSON.stringify({
          event: "discussionDetail",
          discussion: {
            id: "disc-msynth",
            topic: "Mobile parallel synthesis",
            mode: "synthesis",
            modeLabel: "Synthesis",
            managerProvider: "codex",
            managerProviderLabel: "Codex",
            state: "working",
            stateLabel: "Working",
            resolutionStatus: "inProgress",
            resolutionLabel: "In progress",
            burstNumber: 1,
            burstInProgress: true,
            summaryRevision: 1,
            turnCount: 0,
            workspacePath: "/tmp/mobile-synth",
            isGitRepository: true,
            participants: [
              { wire: "antigravity", label: "Agy" },
              { wire: "claude", label: "Claude" },
            ],
            activeTurns: [
              { attemptId: "1", provider: "antigravity", providerLabel: "Agy", role: "contributor", startedAtMs: String(startedAt) },
              { attemptId: "2", provider: "claude", providerLabel: "Claude", role: "contributor", startedAtMs: String(startedAt) },
            ],
            activeTurnStartedAtMs: String(startedAt),
            points: [],
            decisions: [],
            nudges: [],
          },
        }),
      );
      const mobBanner = env.document.getElementById("mobile-discussion-banner");
      assert.ok(
        mobBanner.textContent.includes("Running in parallel: Agy (contributor), Claude (contributor)"),
        `Mobile banner must show parallel active turns; got: ${mobBanner.textContent}`,
      );

      ws.simulateFrame(
        BRIDGE_UI_EVENT,
        JSON.stringify({
          event: "discussionDetail",
          discussion: {
            id: "disc-msynth",
            topic: "Mobile parallel synthesis",
            mode: "synthesis",
            modeLabel: "Synthesis",
            managerProvider: "codex",
            managerProviderLabel: "Codex",
            state: "unread",
            stateLabel: "Finished",
            resolutionStatus: "synthesized",
            resolutionLabel: "Synthesized",
            burstNumber: 1,
            burstInProgress: false,
            summaryRevision: 3,
            turnCount: 3,
            workspacePath: "/tmp/mobile-synth",
            isGitRepository: true,
            currentBrief: "Mobile synthesized brief.",
            handoffPromptPreview: "Implement mobile brief.",
            participants: [
              { wire: "antigravity", label: "Agy" },
              { wire: "claude", label: "Claude" },
            ],
            points: [],
            decisions: [],
            nudges: [],
          },
        }),
      );
      const mobBody = env.document.getElementById("mobile-discussion-body");
      assert.ok(mobBody.querySelector(".pill-synthesized"), "Mobile detail must render pill-synthesized");
      const mobHandoffBtn = findButtonByText(env.document.getElementById("mobile-discussion-bar"), "Hand off");
      assert.ok(mobHandoffBtn && !mobHandoffBtn.disabled, "Mobile SYNTHESIZED must enable Hand off");
      mobHandoffBtn.click();
      const mobProviders = Array.from(
        env.document.getElementById("mobile-handoff-providers").querySelectorAll("button"),
      ).map((b) => b.textContent);
      assert.deepEqual(mobProviders, ["Codex", "Agy", "Claude"]);
    } finally {
      env.cleanup();
    }
  }
}

async function testDesktopAndMobileAutopilotUi() {
  // Desktop: Create dialog defaults to Autopilot ON + Auto implementer, updates on mode/manager
  // switches, supports explicit implementer override and disabling Autopilot, and header renders
  // 1-click Autopilot: ON/OFF toggle + contention pause banner.
  {
    const env = createBrowserEnv(BROWSER_HTML);
    try {
      vm.runInContext(BROWSER_DISCUSSION_JS, env.ctx);
      vm.runInContext(BROWSER_CLIENT_JS, env.ctx);
      await new Promise((resolve) => setImmediate(resolve));
      const ws = env.sockets[0];
      ws.simulateOpen();
      ws.simulateFrame(
        BRIDGE_PARENT_STATUS,
        JSON.stringify({
          type: "parent.status",
          trayKey: "worktree:/tmp/auto-repo",
          trayLabel: "auto-repo",
          overlay: "none",
          agentQueue: {
            sidePaneOpen: true,
            activeWorkspacePath: "/tmp/auto-repo",
            activeWorkspaceIsGit: true,
            sessions: [],
            counts: { agents: 0, working: 0, action: 0, unread: 0 },
          },
          panes: [{ trayKey: "worktree:/tmp/auto-repo", trayLabel: "auto-repo", paneId: "1", busy: false, focused: true, activeTray: true }],
        }),
      );

      const createBtn = env.document.getElementById("agent-launch-discussion");
      const topicInput = env.document.getElementById("discussion-create-topic");
      const submitBtn = env.document.getElementById("discussion-create-submit");
      const managerEl = env.document.getElementById("discussion-create-manager");
      const modeEl = env.document.getElementById("discussion-create-mode");
      const autopilotInput = env.document.getElementById("discussion-create-autopilot");
      const implWrap = env.document.getElementById("discussion-create-implementer-wrap");
      const implEl = env.document.getElementById("discussion-create-implementer");

      // Default open: Autopilot checked, Auto (Agy) selected, sends autopilot=true without override.
      createBtn.click();
      assert.equal(autopilotInput.checked, true, "Desktop Autopilot must default to ON");
      assert.equal(implWrap.hidden, false);
      const initialImplLabels = Array.from(implEl.querySelectorAll("button")).map((b) => b.textContent);
      assert.deepEqual(initialImplLabels, ["Auto (Agy)", "Agy", "Codex"]);

      // Switching manager to Codex updates default label to Auto (Codex), then pick explicit Agy.
      managerEl.querySelector('button[data-manager="codex"]').click();
      assert.equal(implEl.querySelector('button[data-implementer=""]').textContent, "Auto (Codex)");
      implEl.querySelector('button[data-implementer="antigravity"]').click();
      topicInput.value = "Autopilot explicit implementer";
      ws.sent.length = 0;
      submitBtn.click();
      const explicitCreate = env.decodedFrames(ws).find(
        (f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "create",
      );
      assert.ok(explicitCreate);
      assert.equal(explicitCreate.json.autopilot, true);
      assert.equal(explicitCreate.json.autopilotImplementer, "antigravity");

      // Reopen, uncheck Autopilot -> hides implementer picker and sends autopilot=false.
      createBtn.click();
      assert.equal(autopilotInput.checked, true);
      autopilotInput.click();
      autopilotInput.dispatchEvent(new FakeEvent("change", { bubbles: true }));
      assert.equal(autopilotInput.checked, false);
      assert.equal(implWrap.hidden, true);
      modeEl.querySelector('button[data-mode="iterative"]').click();
      topicInput.value = "Manual iterative";
      ws.sent.length = 0;
      submitBtn.click();
      const manualCreate = env.decodedFrames(ws).find(
        (f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "create",
      );
      assert.ok(manualCreate);
      assert.equal(manualCreate.json.mode, "iterative");
      assert.equal(manualCreate.json.autopilot, false);
      assert.equal(manualCreate.json.autopilotImplementer, undefined);

      // Header Autopilot: ON toggle + contention waiting banner.
      ws.simulateFrame(
        BRIDGE_UI_EVENT,
        JSON.stringify({ event: "openDiscussion", discussionId: "disc-auto-1" }),
      );
      ws.simulateFrame(
        BRIDGE_UI_EVENT,
        JSON.stringify({
          event: "discussionDetail",
          discussion: {
            id: "disc-auto-1",
            topic: "Autopilot contention check",
            mode: "synthesis",
            modeLabel: "Synthesis",
            managerProvider: "antigravity",
            managerProviderLabel: "Agy",
            autopilotEnabled: true,
            autopilotEffectiveImplementerProvider: "antigravity",
            autopilotEffectiveImplementerProviderLabel: "Agy",
            state: "unread",
            stateLabel: "Finished",
            resolutionStatus: "recommendationWithDissent",
            resolutionLabel: "Recommendation with dissent",
            burstNumber: 1,
            burstInProgress: false,
            summaryRevision: 2,
            turnCount: 3,
            workspacePath: "/tmp/auto-repo",
            isGitRepository: true,
            currentBrief: "Draft with contention.",
            participants: [
              { wire: "antigravity", label: "Agy" },
              { wire: "codex", label: "Codex" },
            ],
            points: [],
            decisions: [],
            nudges: [],
          },
        }),
      );
      const headerActions = env.document.getElementById("discussion-header-actions");
      const bannerEl = env.document.getElementById("discussion-status-banner");
      assert.ok(
        bannerEl.textContent.includes("Autopilot paused: resolve contention"),
        `Expected Autopilot contention hint in banner; got: ${bannerEl.textContent}`,
      );
      const autoBtn = findButtonByText(headerActions, "Autopilot: ON");
      assert.ok(autoBtn, "Header must show Autopilot: ON button");
      ws.sent.length = 0;
      autoBtn.click();
      const toggleOff = env.decodedFrames(ws).find(
        (f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "setAutopilot",
      );
      assert.ok(toggleOff, "Clicking Autopilot: ON must send setAutopilot");
      assert.equal(toggleOff.json.discussionId, "disc-auto-1");
      assert.equal(toggleOff.json.autopilot, false);
    } finally {
      env.cleanup();
    }
  }

  // Mobile: Create sheet defaults to Autopilot ON + implementer selector, and discussion bar
  // shows Autopilot: ON/OFF toggle sending setAutopilot.
  {
    const env = createBrowserEnv(MOBILE_HTML);
    try {
      vm.runInContext(MOBILE_JS, env.ctx);
      await new Promise((resolve) => setImmediate(resolve));
      const ws = env.sockets[0];
      ws.simulateOpen();
      ws.simulateFrame(
        BRIDGE_PARENT_STATUS,
        JSON.stringify({
          trayKey: "worktree:/tmp/auto-mobile",
          trayLabel: "auto-mobile",
          activeOverlay: "none",
          agentQueue: {
            activeWorkspacePath: "/tmp/auto-mobile",
            activeWorkspaceIsGit: true,
            sessions: [],
            counts: { agents: 0, working: 0, action: 0, unread: 0 },
          },
        }),
      );

      env.document.getElementById("mobile-new-btn").click();
      env.document.getElementById("mobile-provider-picker").querySelector('button[data-provider="discussion"]').click();
      const mobAutoInput = env.document.getElementById("mobile-discussion-autopilot");
      const mobImplEl = env.document.getElementById("mobile-discussion-implementer");
      assert.equal(mobAutoInput.checked, true, "Mobile Autopilot must default to ON");
      mobImplEl.querySelector('button[data-disc-implementer="codex"]').click();
      env.document.getElementById("mobile-initial-prompt").value = "Mobile autopilot task";
      ws.sent.length = 0;
      env.document.getElementById("mobile-launch-btn").click();
      const mobCreate = env.decodedFrames(ws).find(
        (f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "create",
      );
      assert.ok(mobCreate);
      assert.equal(mobCreate.json.autopilot, true);
      assert.equal(mobCreate.json.autopilotImplementer, "codex");

      ws.simulateFrame(
        BRIDGE_UI_EVENT,
        JSON.stringify({ event: "openDiscussion", discussionId: "disc-mauto" }),
      );
      ws.simulateFrame(
        BRIDGE_UI_EVENT,
        JSON.stringify({
          event: "discussionDetail",
          discussion: {
            id: "disc-mauto",
            topic: "Mobile autopilot bar",
            mode: "synthesis",
            modeLabel: "Synthesis",
            managerProvider: "antigravity",
            managerProviderLabel: "Agy",
            autopilotEnabled: false,
            autopilotEffectiveImplementerProvider: "antigravity",
            autopilotEffectiveImplementerProviderLabel: "Agy",
            state: "unread",
            stateLabel: "Finished",
            resolutionStatus: "synthesized",
            resolutionLabel: "Synthesized",
            burstNumber: 1,
            burstInProgress: false,
            summaryRevision: 2,
            turnCount: 3,
            workspacePath: "/tmp/auto-mobile",
            isGitRepository: true,
            currentBrief: "Ready.",
            participants: [
              { wire: "antigravity", label: "Agy" },
              { wire: "codex", label: "Codex" },
            ],
            points: [],
            decisions: [],
            nudges: [],
          },
        }),
      );
      const mobAutoBtn = findButtonByText(env.document.getElementById("mobile-discussion-bar"), "Autopilot: OFF");
      assert.ok(mobAutoBtn, "Mobile discussion bar must show Autopilot: OFF toggle");
      ws.sent.length = 0;
      mobAutoBtn.click();
      const mobToggleOn = env.decodedFrames(ws).find(
        (f) => f.kind === BROWSER_DISCUSSION_ACTION && f.json?.action === "setAutopilot",
      );
      assert.ok(mobToggleOn);
      assert.equal(mobToggleOn.json.discussionId, "disc-mauto");
      assert.equal(mobToggleOn.json.autopilot, true);
    } finally {
      env.cleanup();
    }
  }
}

async function main() {
  testJsSyntaxValidation();
  testDesktopDiscussionControllerBehavior();
  await testDesktopClientIntegrationBehavior();
  testMobileDiscussionBehavior();
  testDesktopRound2Hardening();
  testMobileRound2Hardening();
  await testMobileRound2HandoffArchiveAndReconnect();
  await testDesktopAndMobileRound3Hardening();
  await testDesktopAndMobileRound4Hardening();
  await testDesktopAndMobileRound5Hardening();
  await testDesktopAndMobileRound6Hardening();
  await testDesktopAndMobileRound7Hardening();
  await testDesktopAndMobileRound8Hardening();
  await testDesktopAndMobileRound9Hardening();
  await testDesktopAndMobileRound10Hardening();
  await testDesktopAndMobileRound11Hardening();
  await testDesktopAndMobileRound12Hardening();
  await testDesktopAndMobileRound13Hardening();
  await testDesktopAndMobileRound14Hardening();
  await testDesktopAndMobileRound15Hardening();
  await testDesktopAndMobileSlice3CodingReviewUi();
  await testDesktopSlice4QuoteIntoDiscussion();
  await testDesktopAndMobileLiveTurnProgressBanner();
  await testDesktopAndMobileSynthesisModeUi();
  await testDesktopAndMobileAutopilotUi();
  console.log("discussion_ui_behavior_test: all desktop and mobile UI behavior checks passed");
}

main().catch((err) => {
  console.error(err);
  process.exit(1);
});
