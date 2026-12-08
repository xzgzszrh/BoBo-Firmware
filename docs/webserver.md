# Metalio file transfer

File transfer moves files between a computer or phone and the device's SD card.
Open it from **我的 → 文件传输**.

## Modes

| Mode | Use when |
|------|----------|
| **Join Network** | The device joins a saved or chosen 2.4 GHz Wi-Fi network. |
| **Create Hotspot** | The device creates its own `BoBo-Reader` network. |
| **USB Drive** (3.97" only) | The SD card appears on the computer as a USB drive. |

In the Wi-Fi modes the device shows a QR code and two URLs: `http://bobo.local/`
(mDNS) and the IP address, for example `http://192.168.1.102/`. In hotspot mode
a second QR code joins the network first; the fallback IP is `http://192.168.4.1/`.

Leaving file transfer restarts the device to return its memory to the reader.

## Web pages

- **Home**: firmware version, IP address, free memory.
- **File Manager**: browse folders, upload (WebSocket, with HTTP as a fallback;
  drag and drop works), download, create folders, rename, move and delete.
- **Settings**: device settings and saved Wi-Fi networks. Saved passwords are
  never returned.
- **Fonts**: list, upload (`.cpfont`) and delete SD-card font families.

## Clients

`curl`, WebDAV clients and WebSocket clients work while the server runs. See
[webserver-endpoints.md](./webserver-endpoints.md).

## Security

- HTTP on port 80, WebSocket uploads on port 81, WebDAV on port 80.
- There is no authentication: use trusted networks or the hotspot.
- Credential stores (Wi-Fi, settings, the 微信读书 session) are never served or
  written over the network.
- The server stops when you leave file transfer.
