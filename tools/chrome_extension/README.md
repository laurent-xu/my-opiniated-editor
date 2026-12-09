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
