#include <array>
#include <cstdint>
#include <string>
#include <string_view>

#include "src/bridge/browser/browser_assets.h"

namespace moe::bridge {
namespace {

constexpr std::string_view ICON_192_BASE64 =
    "iVBORw0KGgoAAAANSUhEUgAAAMAAAADACAYAAABS3GwHAAADoElEQVR42u3du1ErQRRF0evjUQoA"
    "gwCIjEyIhwTIBUwMfEiAj6ia7r49ZxnbfcbjrBkJRq26udx+SqmV/wQBIAEgASABIAEgASABIAEg"
    "ASABIAEgASABIAEgAbCkh5cnLQwAI9fGOMrglQyiDF/JEMrwlQyhdhj+5f5OG7YDhOo6fgPKwhAF"
    "wPBB6IKgDF/JEMr4lYygVo7fCPQbhFMAMH51RrAEgB+4rkWwNQDjV3cEZfxKRlDGr2QEAAgA41cq"
    "guEA/CB1JILWAFz9tdtdoFz9lXwXKFd/Jd8FytVfyXcBAAQAAALA+BWIAAABAIAAAEAAACAAABAA"
    "AAgAj0Do5I9EACAAABAAAAgAAAQAAAIAAAEAgAAAQAAAIAA6Anh8ff42gwEgGgAEAMQDAAEAACAA"
    "AAAIAAAAAgAAAAEAACAAAAAIAAAAAgAAAAEAACAAAAAIANjwaVAIAIh/HHoEAhAA2OrzABAAEP+B"
    "GAgA8Ikw7wsA8JFIdwMAfCYYAgB8KB4CAJwK4X0BAI5FcTcAwLlAEADgYCwIAHAynPcFADga0d0A"
    "AGeDQgCAw3EhAMDp0N4XAOB4dHcDAHw/AAQA+IIMCADwDTHeFwDgK5IcwQKA7wgDAABfkgcAAL4l"
    "0sG8APiaVMezA+AOAAAA3gMAAIDfAgEAgL8DAACA8QMAgOEbPwDGb/wAGL/xA+D1vgBw1RcAxi8A"
    "jF8AeL0vAFz1BYDxCwDjFwBe7wsAV30BYPwCwPgFgNf7AiDjqv/28b5dADQBcIaXPAAAEP16HwAA"
    "ol/vAwBA9JtdAACIPqoEAACiD6oCAIDpADr9rhsAAKIPqAUAgOjjyQEAYAqArn/uBwCAoQC6P+8C"
    "AADDAOzwwBcAAAwB4GlKT4PGAjAeACIBGA0AsQAMBgCfCRYAAAgAAAQAAAIAAAEAgAAAQAAAIAAA"
    "EABHIvDD0gwAR2wXAAEAgAAAQAAAIAAAEAAACAAIdOLxAyAAABAAAwBAoM6PQBwOwF1Au139hwOA"
    "QJ2v/ocDcBfQTlf/KQAgUNer/xAAEGiX8QMgAEb8oxBoh/EPBQCBuo9/OAAI1Hn8ywBAoGvGfwoA"
    "EKjr+KcB+A0BCIa/avxTAUCgbuOfDgAEdRn+UgB/IQAha/irxr8UwDUIYDj36FePfzmA/0LQueqw"
    "vRYAQDB8AEAwfACAMHgA4DByACQAJAAkACQAJAAkACQAJAAkACQAJAAkACQAJAAkAKQf+wLKMtUZ"
    "eGttvwAAAABJRU5ErkJggg==";

constexpr std::string_view ICON_512_BASE64 =
    "iVBORw0KGgoAAAANSUhEUgAAAgAAAAIACAYAAAD0eNT6AAAOr0lEQVR42u3dsVXsShRFQfl4LALA"
    "IAAiIxPiIQFyARMDH2IYloTUd5dRCagZzlYP//3t7uH+BwBo2TwEABAAAIAAAAAEAAAgAAAAAQAA"
    "CAAAQAAAAAIAABAAAIAAAAAEAAAgAAAAAQAACAAAQAAAAAIAABAAACAAAAABAAAIAABAAAAAAgAA"
    "EAAAgAAAAAQAACAAAAABAAAIAABAAAAAAgAAEAAAgAAAAAQAACAAAEAAAAACAAAQAACAAAAABAAA"
    "IAAAAAHART2/vwJxfhcKAIw5gGgQABh7AFEgADD4AIJAAGD0AcSAAMDoA4gBAYDRBxADAgDDDyAE"
    "BIDRB0AMCADDD4AQEACGHwAhIACM/00enh4BDiUCBAAnD79fREAtCmyMAMgOv180gBgQAgIgMP5+"
    "mQCCQAQIAMMPIASEgACYNv5+QQBiQAQIAMMPIASEgACYOP4+/AD7h4CtEgCXHX8fdoBjQ8BmCYBL"
    "jb8PN8D/hYDtEgCnj78PM8A5IWDDBIC3fgC3AQgAb/0AbgMQAMYfQAQIAONv/AFEgAAw/oYfYFgI"
    "2DwBYPwBRIAAMP7GH0AECAABYPwBRkeAADD+xh9ABAgA42/4AUohIACMv/EHEAECwPgbfwARIAB8"
    "5w+AvwkQAN7+AXALIACMPwAiQAAYfwBEgABYLgB8YADaESAAjD8AIkAAuPoHwFcBAsDbPwBuAQSA"
    "8QdABAiAhQLABwJABAgAb/8ACIDxEbAZfx8EABHQi4DN1T8AIkAAePsHQAAEImDz9g+ACBAA3v4B"
    "EACBCNi8/QMgAgSAAABAAAgA4w+ACJgYAQIAAASA8QdABBQiQAAAgACYGwB+sAHYMwIEgLd/ANwC"
    "CAABAIAAEACu/wHwNYAA8PYPgFsAAeDtHwC3AAJAAAAgAASA638AfA0gAAQAAAJAABh/AHwNIAAE"
    "AAACYHAAuP4HwNcAAsD4A+AWQAAIAAAEgAAAAAEgAABAACwYAP4AEAB/CCgAjD8AbgEEgAAAQAAI"
    "AAAQAAIAAASAAAAAASAAAEAACAAAEAACAAABIAAEAAACQAAIAAAEgAAQAAAIAAEgAAAQAALA/wgI"
    "gMEBsFIECAAAEAACAAAEgAAAAAEgAAAQAAJAAAAgAASAAABAAAgAAQCAABAAAgAAASAABAAAAkAA"
    "CAAABIAAEAAACAABIAAAEAACQAAAIAAEgAAAQAAIAAEAgAAQAAAgAAQAAAgAAQAAAkAAAIAAEAAA"
    "IAAEAAACQAAIAAAEgAAQAAAIAAEgAAAQAAJAAAAgAASAAABAAAgAAXCil4+3P/HsAAEgAARAMACE"
    "ACAABIAACAeACAAEgAAQANEAEAGAABAAAiAaACIAEAACQABEA0AIAAJAAAiAcACIAEAACAABEA0A"
    "EQAIAAEgAKIBIAIAASAABEA0AIQAIAAEgAAIB4AIAASAABAA0QAQAYAAEAACIBoAIgAQAAJAAEQD"
    "QAgAAkAACIBwAIgAQAAIAAEQDQARAAgAASAAogEgAgABIAAEQDQAhAAgAASAAAgHgAgABIAAEADR"
    "ABABgAAQAAIgGgAiABAAAkAARANACAACQAAIgHAAiABAAAgAARANABEACAABIACiASACAAEgAARA"
    "NACEACAABIAACAeACAAEgAAQANEAEAGAABAAAiAaACIAEAACQABEA0AIAAJAAAiAcACIAEAACACi"
    "ASACAAEgAIgGgAgABIAAIBoAQgAQAAKAcACIAEAACABEAIAAEACIAAABIABIRIAQAASAAEAEAAgA"
    "AYCvBAAEgABABAAIAAEgAoQAIAAEgAAQASIAEAACQAAIAREACAABIABEgAgABIAAEAAiQAgAAkAA"
    "CAARIAIAASAABIAQEAGAABAAAkAEiABAAAgAASAChAAgAASAABABIgAQAAJAAAgBEQAIAAEgAESA"
    "CAAEgABABAgBQAAIAESACAAEgABACIgAQAAIAESACAAEgABABAgBQAAIAESACAABIAAEAEJABIAA"
    "EAACABEgAkAACAABgAgQAiAABIAAQASIABAAAkAAIAScMwgAASAAEAGAABAAAgBfCQACQAAIABEg"
    "AgABIAAEgBAQAYAAEAACQASIAEAACAABIAKEACAABAAiQAQAAkAAIAREACAABAAiQAQAAkAAIAKE"
    "ACAABAAiQAQAAkAAIAREAAgAASAAEAEiAASAABAAiAAhAAJAAAgARIAIAAEgAAQAQkAEgAAQAAIA"
    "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";

std::string decode_base64(std::string_view const input) {
  std::array<int, 256> table{};
  table.fill(-1);
  constexpr std::string_view ALPHABET =
      "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  for (int index = 0; index < 64; ++index) {
    table[static_cast<unsigned char>(ALPHABET[static_cast<std::size_t>(index)])] = index;
  }

  std::string output;
  output.reserve((input.size() * 3U) / 4U);
  std::uint32_t value = 0U;
  int bits = -8;
  for (unsigned char const ch : input) {
    if (ch == '=') {
      break;
    }
    int const decoded = table[ch];
    if (decoded < 0) {
      continue;
    }
    value = (value << 6U) | static_cast<std::uint32_t>(decoded);
    bits += 6;
    if (bits >= 0) {
      output.push_back(static_cast<char>((value >> static_cast<unsigned>(bits)) & 0xFFU));
      bits -= 8;
    }
  }
  return output;
}

}  // namespace

std::string mobile_manifest() {
  return R"JSON({
  "name": "MOE Mobile",
  "short_name": "MOE",
  "description": "Mobile agent workspace for my-opiniated-editor",
  "start_url": "/m",
  "scope": "/",
  "display": "standalone",
  "background_color": "#0b1110",
  "theme_color": "#0b1110",
  "icons": [
    {
      "src": "/m/icon-192.png",
      "sizes": "192x192",
      "type": "image/png",
      "purpose": "any maskable"
    },
    {
      "src": "/m/icon-512.png",
      "sizes": "512x512",
      "type": "image/png",
      "purpose": "any maskable"
    }
  ]
}
)JSON";
}

std::string mobile_service_worker_js() {
  return R"JS(self.addEventListener("install", () => {
  self.skipWaiting();
});

self.addEventListener("activate", (event) => {
  event.waitUntil(self.clients.claim());
});

self.addEventListener("push", (event) => {
  let payload = {
    title: "MOE Agent Update",
    body: "An agent session needs your attention.",
    url: "/m",
    tag: "moe-agent",
  };
  if (event.data) {
    try {
      const parsed = event.data.json();
      if (parsed && typeof parsed === "object") {
        payload = {
          title: parsed.title || payload.title,
          body: parsed.body || payload.body,
          url: parsed.url || payload.url,
          tag: parsed.tag || payload.tag,
          sessionId: parsed.sessionId || "",
        };
      }
    } catch (_) {
      const text = event.data.text();
      if (text) {
        payload.body = text;
      }
    }
  }
  event.waitUntil(
    self.registration.showNotification(payload.title, {
      body: payload.body,
      tag: payload.tag,
      renotify: true,
      icon: "/m/icon-192.png",
      badge: "/m/icon-192.png",
      data: {
        url: payload.url || "/m",
        sessionId: payload.sessionId || "",
      },
    }),
  );
});

self.addEventListener("notificationclick", (event) => {
  event.notification.close();
  const data = event.notification.data || {};
  const targetUrl = typeof data.url === "string" && data.url.startsWith("/") ? data.url : "/m";
  const sessionId = typeof data.sessionId === "string" ? data.sessionId : "";

  event.waitUntil(
    self.clients.matchAll({ type: "window", includeUncontrolled: true }).then((clients) => {
      for (const client of clients) {
        try {
          const parsed = new URL(client.url);
          if (parsed.pathname === "/m" || parsed.pathname === "/m/") {
            if (sessionId) {
              client.postMessage({ type: "openSession", sessionId });
            }
            if ("focus" in client) {
              return client.focus();
            }
          }
        } catch (_) {}
      }
      if (self.clients.openWindow) {
        return self.clients.openWindow(targetUrl);
      }
      return undefined;
    }),
  );
});
)JS";
}

std::string mobile_icon_png(int const size) {
  static std::string const ICON_192 = decode_base64(ICON_192_BASE64);
  static std::string const ICON_512 = decode_base64(ICON_512_BASE64);
  return size >= 512 ? ICON_512 : ICON_192;
}

}  // namespace moe::bridge
