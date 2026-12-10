# Chrome Extension: Two-Way Clipboard Sync

This MV3 extension synchronizes your client OS clipboard with
`my-opiniated-editor` over your open, already-authenticated editor tab WebSocket
(no extra tokens or reverse-proxy auth holes).

## Load Unpacked in Chrome

1. Open `chrome://extensions`.
2. Enable **Developer mode**.
3. Click **Load unpacked** and select this directory (`tools/chrome_extension`).
4. Reload any already-open `my-opiniated-editor` browser tab.

## Privacy Controls

Click the extension icon to:

- **Pause / Resume** sync (recommended before copying passwords from a password manager).
- Switch between **Continuous background sync (500 ms)** and **Sync only on editor focus**.

## Custom Origins

By default, `manifest.json` attaches only to `localhost`, `127.0.0.1`, `[::1]`,
and `*.ts.net` origins (and activates only on pages marked with
`data-moe-clipboard-bridge="v1"`). If you host `my-opiniated-editor` on a custom
LAN IP or domain, add its origin pattern to `content_scripts[0].matches` in
`manifest.json` and click **Reload** in `chrome://extensions`.
