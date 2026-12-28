# Shuttle on a server without a screen

Tested on Ubuntu 24.04 with Shuttle 160.1.0.

Shuttle normally opens a real window. A server has no screen for it, so give it a virtual one. You can then look at that window
from your own computer when an agent needs you, for example to sign in.

| You want | Use |
| --- | --- |
| The agent works alone, no window needed | `shuttle --headless` |
| A real window that nobody has to see | Xvfb (1) |
| A real window that you can open and use from your computer | VNC through SSH (2) |
| Shuttle on your own computer, only the agent on the server | the SSH tunnel in ["Agent on another machine"](MCP.md#agent-on-another-machine) |

Only use a server you trust and don't share: every user and program on it can reach port 9222, and with it the agents' logins.

## 1. A window nobody sees

```bash
sudo apt install xvfb xauth
xvfb-run -a -s "-screen 0 1920x1080x24" shuttle --window-size=1920,1080 --window-position=0,0
```

The agent on the server connects to `http://127.0.0.1:9222/mcp` as usual.

## 2. A window you can open from your computer

On the server, once (choose a password; answer `n` to the view-only question):

```bash
sudo apt install tigervnc-standalone-server tigervnc-tools openbox
mkdir -p -m 700 ~/.vnc && tigervncpasswd ~/.vnc/passwd
```

Start the display, a window manager and Shuttle:

```bash
Xtigervnc :5 -localhost -rfbport 5905 -geometry 1920x1080 -depth 24 -SecurityTypes VncAuth -PasswordFile ~/.vnc/passwd &
until [ -S /tmp/.X11-unix/X5 ]; do sleep 0.2; done
DISPLAY=:5 openbox &
DISPLAY=:5 shuttle --start-maximized &
```

On your computer, keep this open and point a VNC viewer at `127.0.0.1:5905`:

```bash
ssh -N -L 127.0.0.1:5905:127.0.0.1:5905 user@server
```

Click the agent's tab, sign in, then disconnect the viewer. **Leave the tab and the window open:** closing the window closes the
agent's tabs. The agent goes on in the same tab, and the login stays in that agent's storage.

## 3. Keep it running

(2) ends when the SSH connection drops. As a systemd service of your user, the same setup starts with the server and comes back after a
crash. Do the "once" step of (2) first and stop what you started there. Then:

```bash
mkdir -p ~/.config/systemd/user && cd ~/.config/systemd/user
cat > shuttle-display.service <<'UNIT'
[Unit]
Description=Virtual display for Shuttle (VNC on localhost only)

[Service]
ExecStart=/usr/bin/Xtigervnc :5 -localhost -rfbport 5905 -geometry 1920x1080 -depth 24 -SecurityTypes VncAuth -PasswordFile %h/.vnc/passwd
ExecStartPost=/bin/sh -c 'until [ -S /tmp/.X11-unix/X5 ]; do sleep 0.2; done'
Restart=on-failure

[Install]
WantedBy=default.target
UNIT
cat > shuttle-wm.service <<'UNIT'
[Unit]
Description=Window manager for Shuttle's virtual display
BindsTo=shuttle-display.service
After=shuttle-display.service

[Service]
Environment=DISPLAY=:5
ExecStart=/usr/bin/openbox
Restart=on-failure

[Install]
WantedBy=shuttle-display.service
UNIT
cat > shuttle.service <<'UNIT'
[Unit]
Description=Shuttle Browser
BindsTo=shuttle-display.service
After=shuttle-display.service shuttle-wm.service

[Service]
Environment=DISPLAY=:5
ExecStart=/usr/bin/shuttle --start-maximized
Restart=always
KillMode=mixed

[Install]
WantedBy=shuttle-display.service
UNIT
systemctl --user daemon-reload
systemctl --user enable --now shuttle-display shuttle-wm shuttle
sudo loginctl enable-linger "$USER"
```

- State and restart: `systemctl --user status shuttle`, `systemctl --user restart shuttle`. Stop everything:
  `systemctl --user stop shuttle-display`.
- "Exit" in Shuttle's menu only restarts it here. Use `systemctl --user stop shuttle` instead.
- After an update (`sudo apt upgrade`), restart the service to run the new version.
- A restart keeps the agents and their logins; open tabs and sessions end.
- Keep `KillMode=mixed`: it lets Shuttle save the newest logins when it stops. With systemd's default they can be lost.

## Good to know

- Keep `-localhost`. Without it the VNC port is open to the network, and this VNC setup isn't encrypted; the SSH tunnel is.
- A black VNC screen means that no window is open. The agent's next tab opens one.
- Missing characters show as boxes: `sudo apt install fonts-noto-cjk` for Chinese, Japanese and Korean,
  `fonts-noto-color-emoji` for emoji.
- Without a graphics card there may be no WebGL, so maps and 3D pages can stay empty.
