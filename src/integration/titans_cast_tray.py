#!/usr/bin/env python3
import argparse
import json
import os
import re
import shutil
import signal
import socket
import subprocess
import sys
from pathlib import Path
from typing import Any

from PyQt6.QtCore import QProcess, QTimer
from PyQt6.QtGui import QAction, QIcon
from PyQt6.QtWidgets import QApplication, QMenu, QMessageBox, QStyle, QSystemTrayIcon


def default_socket_path() -> str:
    runtime = os.environ.get("XDG_RUNTIME_DIR")
    if runtime and Path(runtime).is_dir() and os.access(runtime, os.W_OK | os.X_OK):
        return os.path.join(runtime, "titans-cast-receiver.sock")
    return f"/tmp/titans-cast-receiver-{os.getuid()}.sock"


def send_command(command: str) -> dict[str, Any]:
    request = json.dumps({"command": command}).encode("utf-8")
    with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as client:
        client.settimeout(2.0)
        client.connect(default_socket_path())
        client.sendall(request)
        response = bytearray()
        while chunk := client.recv(4096):
            response.extend(chunk)
    return json.loads(response.decode("utf-8"))


CHROME_NAMES = (
    "google-chrome-stable", "google-chrome", "chromium", "chromium-browser",
    "google-chrome-beta", "google-chrome-unstable", "brave", "brave-browser",
)


def find_chrome() -> str | None:
    for name in CHROME_NAMES:
        path = shutil.which(name)
        if path:
            return path
    return None


def chrome_command(status: dict[str, Any]) -> str:
    cert = status.get("openscreen", {}).get("developerCertificate", "")
    if not cert:
        return ""
    browser = find_chrome() or "google-chrome-stable"
    return f"{browser} --cast-developer-certificate-path={cert}"


def describe_status(status: dict[str, Any], running: bool) -> str:
    state = status.get("state")
    if not state:
        return "Receiver: running" if running else "Receiver: stopped"
    media = status.get("mediaPlayer") or {}
    if media.get("playerState") in ("PLAYING", "PAUSED", "BUFFERING"):
        title = media.get("title")
        verb = {"PLAYING": "playing", "PAUSED": "paused", "BUFFERING": "loading"}[
            media["playerState"]
        ]
        return f"Receiver: {verb} a cast video" + (f" - {title}" if title else "")
    if ((status.get("dial") or {}).get("apps") or {}).get("YouTube") == "running":
        return "Receiver: YouTube is open (cast from the YouTube app)"
    labels = {
        "ready": "Receiver: ready - waiting for a sender",
        "streaming": "Receiver: casting now",
        "starting": "Receiver: starting…",
        "stopped": "Receiver: stopped",
        "failed": "Receiver: failed (see Show Status)",
    }
    return labels.get(state, f"Receiver: {state}")


def project_root() -> Path:
    return Path(__file__).resolve().parents[2]


def openscreen_missing(config_path: Path | None) -> bool:
    """True when this source folder has no Open Screen receiver, which does the casting."""
    root = project_root()
    if (root / "third_party/openscreen-src/openscreen/out/Release/cast_receiver").is_file():
        return False
    if shutil.which("cast_receiver") or os.environ.get("TITANS_OPENSCREEN_RECEIVER"):
        return False
    try:
        config = json.loads(config_path.read_text(encoding="utf-8")) if config_path else {}
    except (OSError, ValueError):
        return True
    if not isinstance(config, dict):
        return True
    path = config.get("openscreen_receiver_path")
    return config.get("backend") != "native" and not (
        isinstance(path, str) and path and Path(path).expanduser().is_file()
    )


def receiver_command(
    config_path: Path | None, explicit_receiver: str | None
) -> tuple[list[str], bool]:
    config_args = ["--config", str(config_path)] if config_path else []
    root = project_root()
    candidates = [explicit_receiver] if explicit_receiver else [
        shutil.which("titans-cast-receiver"),
        str(root / "build" / "titans-cast-receiver"),
    ]
    local_binary = root / "build" / "titans-cast-receiver"
    can_build = (root / "scripts/build.sh").is_file()
    for candidate in candidates:
        if not candidate or not Path(candidate).is_file():
            continue
        if candidate == str(local_binary) and can_build and openscreen_missing(config_path):
            continue
        try:
            check = subprocess.run(
                [candidate, "--help"],
                capture_output=True,
                check=False,
                timeout=5,
            )
        except (OSError, subprocess.TimeoutExpired):
            continue
        if check.returncode == 0:
            return [candidate, *config_args], False
    if explicit_receiver:
        raise FileNotFoundError(f"Receiver executable cannot run: {explicit_receiver}")
    if can_build:
        return [str(local_binary), *config_args], True
    raise FileNotFoundError(
        "Cannot run a receiver binary and cannot build from source. "
        "Install dependencies or pass a working executable with --receiver."
    )


class ReceiverTray:
    def __init__(
        self,
        app: QApplication,
        config_path: Path | None,
        receiver_path: str | None,
    ) -> None:
        self.app = app
        self.last_status: dict[str, Any] = {}
        self.process: subprocess.Popen[bytes] | None = None
        self.command, self.needs_build = receiver_command(config_path, receiver_path)
        self.root = project_root()
        state_home = Path(
            os.environ.get("XDG_STATE_HOME", Path.home() / ".local/state")
        )
        self.log_path = state_home / "titans-cast-receiver/receiver.log"
        self.build_process: QProcess | None = None
        self.build_output = bytearray()
        self.build_step = ""
        self.tray = QSystemTrayIcon(
            QIcon.fromTheme(
                "video-display",
                app.style().standardIcon(QStyle.StandardPixmap.SP_ComputerIcon),
            )
        )
        self.tray.setToolTip("Titans Cast Receiver")

        self.menu = QMenu()
        self.status_action = QAction("Receiver: checking…", self.menu)
        self.status_action.setEnabled(False)
        self.menu.addAction(self.status_action)
        self.menu.addSeparator()

        self.start_action = QAction("Start Receiver", self.menu)
        self.start_action.triggered.connect(self.start_receiver)
        self.menu.addAction(self.start_action)

        self.stop_action = QAction("Stop Receiver", self.menu)
        self.stop_action.triggered.connect(self.stop_receiver)
        self.menu.addAction(self.stop_action)

        self.chrome_action = QAction("Launch Chrome for Casting…", self.menu)
        self.chrome_action.setEnabled(False)
        self.chrome_action.triggered.connect(self.launch_chrome)
        self.menu.addAction(self.chrome_action)

        self.copy_chrome_action = QAction("Copy Chrome Command", self.menu)
        self.copy_chrome_action.triggered.connect(self.copy_chrome_command)
        self.menu.addAction(self.copy_chrome_action)

        self.details_action = QAction("Show Status", self.menu)
        self.details_action.triggered.connect(self.show_status)
        self.menu.addAction(self.details_action)
        self.menu.addSeparator()

        self.quit_action = QAction("Stop Receiver and Exit", self.menu)
        self.quit_action.triggered.connect(self.stop_receiver_and_exit)
        self.menu.addAction(self.quit_action)

        self.tray.setContextMenu(self.menu)
        self.tray.activated.connect(self.on_activated)
        self.tray.show()

        self.timer = QTimer(app)
        self.timer.setInterval(3000)
        self.timer.timeout.connect(self.refresh_status)
        self.timer.start()
        self.refresh_status()

    def on_activated(self, reason: QSystemTrayIcon.ActivationReason) -> None:
        if reason == QSystemTrayIcon.ActivationReason.Trigger:
            self.menu.popup(self.tray.geometry().center())

    def refresh_status(self) -> None:
        try:
            response = send_command("status")
            status = response.get("status", {})
            running = bool(response.get("ok") and status.get("running"))
            self.last_status = status
            label = describe_status(status, running)
            self.status_action.setText(label)
            self.chrome_action.setEnabled(bool(chrome_command(status)))
            self.tray.setToolTip(f"Titans Cast - {label.removeprefix('Receiver: ')}")
            self.start_action.setEnabled(not running)
            self.stop_action.setEnabled(running)
        except (OSError, ValueError, json.JSONDecodeError):
            process_running = self.process is not None and self.process.poll() is None
            if self.build_process is not None:
                state = f"Receiver: setting up… {self.build_step}".rstrip()
            elif process_running:
                state = "Receiver: starting…"
            elif self.process is not None:
                state = f"Receiver: exited ({self.process.returncode})"
            elif self.needs_build:
                state = "Receiver: preparing"
            else:
                state = "Receiver: unavailable"
            self.status_action.setText(state)
            self.tray.setToolTip(f"Titans Cast - {state.removeprefix('Receiver: ')}")
            self.start_action.setEnabled(
                self.build_process is None and not process_running
            )
            self.stop_action.setEnabled(False)

    def start_receiver(self) -> None:
        try:
            response = send_command("start")
            if response.get("ok"):
                self.tray.showMessage(
                    "Titans Cast", "Receiver started", QSystemTrayIcon.MessageIcon.Information
                )
            else:
                self.tray.showMessage(
                    "Titans Cast",
                    str(response.get("error", "Could not start receiver")),
                    QSystemTrayIcon.MessageIcon.Warning,
                )
        except (OSError, ValueError, json.JSONDecodeError):
            self.launch_receiver()
        self.refresh_status()

    def launch_receiver(self) -> None:
        if self.process is not None and self.process.poll() is None:
            return
        if self.build_process is not None:
            return
        if self.needs_build:
            self.build_receiver()
            return
        try:
            self.log_path.parent.mkdir(parents=True, exist_ok=True)
            with self.log_path.open("ab") as log_file:
                self.process = subprocess.Popen(
                    self.command,
                    cwd=self.root,
                    stdin=subprocess.DEVNULL,
                    stdout=log_file,
                    stderr=subprocess.STDOUT,
                    start_new_session=True,
                )
            self.tray.showMessage(
                "Titans Cast", "Starting receiver…", QSystemTrayIcon.MessageIcon.Information
            )
        except OSError as error:
            QMessageBox.critical(None, "Titans Cast", f"Could not start receiver:\n{error}")

    def build_receiver(self) -> None:
        self.status_action.setText("Receiver: building for this system…")
        self.start_action.setEnabled(False)
        self.build_output.clear()
        self.build_process = QProcess(self.app)
        self.build_process.setWorkingDirectory(str(self.root))
        self.build_process.setProcessChannelMode(
            QProcess.ProcessChannelMode.MergedChannels
        )
        self.build_process.readyReadStandardOutput.connect(self.collect_build_output)
        self.build_process.finished.connect(self.finish_build_step)
        self.build_process.errorOccurred.connect(self.build_process_error)
        self.tray.showMessage(
            "Titans Cast",
            "Setting up the receiver on this PC. The first time this downloads about "
            "7.5 GB and takes 5 to 30 minutes; it starts by itself when it is ready.",
            QSystemTrayIcon.MessageIcon.Information,
        )
        # In the background: the PC stays usable while it builds.
        # A session of its own, so that cancel_build() can end all its programs.
        self.build_process.start(
            "setsid", ["nice", "-n", "15", "bash", str(self.root / "scripts/build.sh")]
        )

    def cancel_build(self) -> None:
        """Stop a running setup; the next start carries on where it stopped."""
        process, self.build_process = self.build_process, None
        if process is None or process.state() == QProcess.ProcessState.NotRunning:
            return
        process.finished.disconnect(self.finish_build_step)
        process.errorOccurred.disconnect(self.build_process_error)
        try:
            os.killpg(process.processId(), signal.SIGTERM)
        except (ProcessLookupError, PermissionError):
            pass
        process.waitForFinished(5000)

    def collect_build_output(self) -> None:
        if self.build_process is None:
            return
        text = bytes(self.build_process.readAllStandardOutput())
        self.build_output.extend(text)
        for line in text.decode(errors="replace").splitlines():
            if line.startswith("[Titans] "):
                self.build_step = line.removeprefix("[Titans] ")[:60]
            elif match := re.match(r"\[(\d+)/(\d+)\] ", line):
                self.build_step = f"building {match[1]} of {match[2]}"
        if len(self.build_output) > 12000:
            del self.build_output[:-12000]

    def build_process_error(self, error: QProcess.ProcessError) -> None:
        if error != QProcess.ProcessError.FailedToStart:
            return
        message = self.build_process.errorString() if self.build_process else "Unknown error"
        self.build_process = None
        QMessageBox.critical(None, "Titans Cast build failed", message)
        self.refresh_status()

    def finish_build_step(self, exit_code: int, exit_status: QProcess.ExitStatus) -> None:
        self.collect_build_output()
        if exit_status != QProcess.ExitStatus.NormalExit or exit_code != 0:
            output = self.build_output.decode(errors="replace")[-6000:]
            self.build_process = None
            QMessageBox.critical(
                None,
                "Titans Cast build failed",
                "Could not set up the receiver. Check the internet connection, then "
                "press Start Receiver to carry on where it stopped, or run "
                f"bash scripts/setup.sh in a terminal.\n\n{output}",
            )
            self.refresh_status()
            return

        if self.build_process is None:
            return
        self.build_process = None
        self.needs_build = False
        self.command[0] = str(self.root / "build/titans-cast-receiver")
        self.launch_receiver()

    def stop_receiver(self) -> None:
        try:
            response = send_command("stop")
            if not response.get("ok"):
                self.tray.showMessage(
                    "Titans Cast", "Receiver could not be stopped",
                    QSystemTrayIcon.MessageIcon.Warning,
                )
        except (OSError, ValueError, json.JSONDecodeError) as error:
            self.tray.showMessage(
                "Titans Cast", f"Receiver control failed: {error}",
                QSystemTrayIcon.MessageIcon.Warning,
            )
        self.refresh_status()

    def stop_receiver_and_exit(self) -> None:
        if self.build_process is not None:
            self.cancel_build()
            self.app.quit()
            return
        try:
            response = send_command("stop")
            if not response.get("ok"):
                QMessageBox.warning(
                    None,
                    "Titans Cast Receiver",
                    str(response.get("error", "Could not stop the receiver.")),
                )
                return
        except (OSError, ValueError, json.JSONDecodeError) as error:
            if self.process is None or self.process.poll() is not None:
                QMessageBox.warning(
                    None,
                    "Titans Cast Receiver",
                    "The receiver could not be contacted, so shutdown could not "
                    f"be confirmed. Exiting the tray anyway.\n\n{error}",
                )
                self.app.quit()
                return

        if self.process is not None and self.process.poll() is None:
            try:
                self.process.terminate()
                self.process.wait(timeout=5)
            except (OSError, subprocess.TimeoutExpired) as error:
                if self.process.poll() is not None:
                    self.app.quit()
                    return
                QMessageBox.critical(
                    None,
                    "Titans Cast Receiver",
                    f"Receiver did not exit cleanly:\n{error}",
                )
                return

        self.app.quit()

    def copy_chrome_command(self) -> None:
        command = chrome_command(self.last_status)
        if not command:
            self.tray.showMessage(
                "Titans Cast", "Start the receiver first: the command needs its certificate.",
                QSystemTrayIcon.MessageIcon.Warning,
            )
            return
        self.app.clipboard().setText(command)
        self.tray.showMessage(
            "Titans Cast", "Chrome command copied. Quit Chrome completely, then run it.",
            QSystemTrayIcon.MessageIcon.Information,
        )

    def launch_chrome(self) -> None:
        cert = self.last_status.get("openscreen", {}).get("developerCertificate", "")
        browser = find_chrome()
        if not cert or not browser:
            QMessageBox.warning(
                None, "Titans Cast Receiver",
                "Could not find Chrome/Chromium, or the receiver has no certificate yet.\n\n"
                "Use 'Copy Chrome Command' and run it yourself.",
            )
            return
        answer = QMessageBox.question(
            None, "Titans Cast Receiver",
            "Chrome only trusts Titans when it is started with Titans' developer "
            "certificate. If Chrome is already running, the setting is ignored, so "
            "quit every Chrome window first.\n\nLaunch Chrome now?",
        )
        if answer != QMessageBox.StandardButton.Yes:
            return
        try:
            subprocess.Popen(
                [browser, f"--cast-developer-certificate-path={cert}"],
                stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL,
                stderr=subprocess.DEVNULL, start_new_session=True,
            )
        except OSError as error:
            QMessageBox.critical(None, "Titans Cast Receiver", f"Could not start Chrome:\n{error}")

    def show_status(self) -> None:
        try:
            response = send_command("status")
            text = json.dumps(response.get("status", response), indent=2)
        except (OSError, ValueError, json.JSONDecodeError) as error:
            details = ""
            if self.log_path.is_file():
                lines = self.log_path.read_text(errors="replace").splitlines()
                details = "\n\nRecent receiver log:\n" + "\n".join(lines[-20:])
            text = (
                f"Receiver unavailable:\n{error}\n\n"
                f"Log file: {self.log_path}{details}"
            )
        QMessageBox.information(None, "Titans Cast Receiver", text)


def main() -> int:
    parser = argparse.ArgumentParser(description="Titans Cast system-tray launcher")
    parser.add_argument("--config", type=Path)
    parser.add_argument("--receiver", help="Path to titans-cast-receiver executable")
    parser.add_argument(
        "--no-start",
        action="store_true",
        help="Show the tray icon without starting the receiver automatically",
    )
    args = parser.parse_args()

    root = project_root()
    # Explicit --config wins. Otherwise, in a source checkout use the repo's
    # config; when installed pass nothing so the receiver uses (and on first
    # run creates) ~/.config/titans-cast-receiver/config.json.
    config_path: Path | None = args.config
    if config_path is None and (root / "CMakeLists.txt").is_file():
        user_config = Path(os.environ.get("XDG_CONFIG_HOME", Path.home() / ".config")) \
            / "titans-cast-receiver/config.json"
        config_path = user_config if user_config.is_file() else root / "config/default-config.json"
    if config_path is not None and not config_path.is_file():
        parser.error(f"Config file does not exist: {config_path}")

    app = QApplication(sys.argv[:1])
    app.setApplicationName("Titans Cast Receiver")
    app.setQuitOnLastWindowClosed(False)
    if not QSystemTrayIcon.isSystemTrayAvailable():
        QMessageBox.critical(
            None,
            "Titans Cast Receiver",
            "No system tray is available in this desktop session.",
        )
        return 1

    try:
        tray = ReceiverTray(app, config_path, args.receiver)
    except FileNotFoundError as error:
        QMessageBox.critical(None, "Titans Cast Receiver", str(error))
        return 1
    if not args.no_start:
        try:
            running = bool(send_command("status").get("status", {}).get("running"))
        except (OSError, ValueError, json.JSONDecodeError):
            running = False
        if not running:
            tray.launch_receiver()
    return app.exec()


if __name__ == "__main__":
    raise SystemExit(main())
