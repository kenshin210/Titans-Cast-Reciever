#!/usr/bin/env python3
"""Command-line control for a running titans-cast-receiver (installed as titans-cast-ctl).

  titans-cast-ctl status         human-readable status
  titans-cast-ctl status --json  raw status JSON
  titans-cast-ctl start | stop   start/stop casting (the daemon keeps running)
  titans-cast-ctl chrome         print the Chrome command that trusts this receiver
"""
import argparse
import json
import os
import shutil
import socket
import sys
from typing import Any


def default_socket_path() -> str:
    runtime = os.environ.get("XDG_RUNTIME_DIR")
    if runtime and os.path.isdir(runtime) and os.access(runtime, os.W_OK | os.X_OK):
        return os.path.join(runtime, "titans-cast-receiver.sock")
    return f"/tmp/titans-cast-receiver-{os.getuid()}.sock"


def send_command(command: str, socket_path: str | None = None) -> dict[str, Any]:
    path = socket_path or default_socket_path()
    with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as client:
        client.settimeout(5.0)
        client.connect(path)
        client.sendall(json.dumps({"command": command}).encode("utf-8"))
        chunks = []
        while True:
            chunk = client.recv(4096)
            if not chunk:
                break
            chunks.append(chunk)
    return json.loads(b"".join(chunks).decode("utf-8"))


def chrome_command(status: dict[str, Any]) -> str:
    cert = status.get("openscreen", {}).get("developerCertificate", "")
    if not cert:
        return ""
    for name in ("google-chrome-stable", "google-chrome", "chromium", "brave"):
        if shutil.which(name):
            return f"{name} --cast-developer-certificate-path={cert}"
    return f"google-chrome-stable --cast-developer-certificate-path={cert}"


def print_status(status: dict[str, Any]) -> None:
    print(f"Receiver:   {status.get('receiverName', '?')}")
    print(f"Backend:    {status.get('backend', 'native')}")
    print(f"State:      {status.get('state', 'running' if status.get('running') else 'stopped')}")
    print(f"Cast port:  {status.get('castPort', '?')}")
    disc = status.get("discovery")
    if disc:
        live = "advertised" if disc.get("established") else "not yet advertised"
        print(f"Discovery:  {disc.get('backend') or 'off'} ({live})")
    os_status = status.get("openscreen")
    if os_status:
        print(f"Interface:  {os_status.get('interface', '?')}")
        if os_status.get("pid", -1) > 0:
            print(f"Process:    pid {os_status['pid']}, up {os_status.get('uptimeSeconds', 0)}s, "
                  f"{os_status.get('restarts', 0)} restart(s)")
        print(f"Sessions:   {os_status.get('sessionsStarted', 0)} since start")
    dial = status.get("dial")
    if isinstance(dial, dict):
        if not dial.get("running"):
            print(f"YouTube:    off ({dial.get('problem') or 'see the log'})")
        else:
            state = (dial.get("apps") or {}).get("YouTube", "stopped")
            print(f"YouTube:    {'open on this PC' if state == 'running' else 'ready'} "
                  f"(DIAL on port {dial.get('port')}, {dial.get('launches', 0)} launch(es))")
    media = status.get("mediaPlayer")
    if isinstance(media, dict):
        if not media.get("running"):
            print("Media:      off (casting videos needs mpv; see the log)")
        else:
            state = str(media.get("playerState", "IDLE")).lower()
            line = f"Media:      {state}"
            if media.get("title"):
                line += f" - {media['title']}"
            print(line)
            if media.get("lastError"):
                print(f"            last error: {media['lastError']}")
        if os_status.get("developerCertificate"):
            print(f"Cert:       {os_status['developerCertificate']}")
            print(f"            expires {os_status.get('developerCertificateExpires', '?')}")
            print(f"Chrome:     {chrome_command(status)}")
        if os_status.get("lastError"):
            print(f"Last error: {os_status['lastError']}")


def main() -> int:
    parser = argparse.ArgumentParser(description="Control a running Titans Cast receiver")
    parser.add_argument("command", nargs="?", default="status",
                        choices=["status", "start", "stop", "chrome"])
    parser.add_argument("--json", action="store_true", help="print raw JSON")
    parser.add_argument("--socket", help="IPC socket path (default: $XDG_RUNTIME_DIR/...)")
    args = parser.parse_args()

    try:
        ipc_command = "status" if args.command == "chrome" else args.command
        response = send_command(ipc_command, args.socket)
    except (OSError, ValueError) as error:
        print(f"Cannot reach titans-cast-receiver at {args.socket or default_socket_path()}: {error}",
              file=sys.stderr)
        print("Is it running? (systemctl --user status titans-cast-receiver)", file=sys.stderr)
        return 2

    if args.json:
        print(json.dumps(response, indent=2))
        return 0 if response.get("ok") else 1
    if not response.get("ok"):
        print(f"Error: {response.get('error', 'request failed')}", file=sys.stderr)
        return 1
    if args.command == "status":
        print_status(response.get("status", {}))
    elif args.command == "chrome":
        command = chrome_command(response.get("status", {}))
        if not command:
            print("No developer certificate yet (is the Open Screen backend running?)", file=sys.stderr)
            return 1
        print(command)
    else:
        print(f"{args.command}: ok")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
