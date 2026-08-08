#!/usr/bin/env python3
"""Run two Dusklight clients through the multiplayer handshake and world path.

Local mode connects the second game directly to the host. Cloudflared mode
uses a named TCP tunnel and a client-side `cloudflared access tcp` listener.
The test is opt-in because it starts two full game processes.
"""

from __future__ import annotations

import os
from pathlib import Path
import shutil
import socket
import subprocess
import tempfile
import time
import unittest


REPO = Path(__file__).resolve().parents[3]
DEFAULT_RVZ = REPO / "gamebin" / "Legend of Zelda, The - Twilight Princess (Europe) (En,Fr,De,Es,It).rvz"
MOD_ID = "dev_twilitrealm_dusklight_multiplayer"
STAGE = os.environ.get("DUSK_STAGE", "F_SP108,0,0,-1")


def log_text(root: Path) -> str:
    return "\n".join(path.read_text(errors="replace") for path in root.glob("**/dusklight-*.log"))


def wait_for_log(root: Path, marker: str, process: subprocess.Popen[str], timeout: float = 120.0) -> None:
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        text = log_text(root)
        if marker in text:
            return
        if process.poll() is not None:
            raise AssertionError(f"process exited before {marker!r}:\n{text[-4000:]}")
        time.sleep(0.5)
    raise AssertionError(f"timed out waiting for {marker!r}:\n{log_text(root)[-4000:]}")


def wait_for_port(port: int, process: subprocess.Popen[str], timeout: float = 30.0) -> None:
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if process.poll() is not None:
            raise AssertionError("cloudflared access process exited before opening its local port")
        try:
            with socket.create_connection(("127.0.0.1", port), timeout=0.5):
                return
        except OSError:
            time.sleep(0.25)
    raise AssertionError(f"timed out waiting for local TCP port {port}")


def stop_process(process: subprocess.Popen[str] | None) -> None:
    if process is None or process.poll() is not None:
        return
    process.terminate()
    try:
        process.wait(timeout=10)
    except subprocess.TimeoutExpired:
        process.kill()
        process.wait(timeout=10)


class TwoGameIntegrationTest(unittest.TestCase):
    @unittest.skipUnless(
        os.environ.get("DUSK_RUN_GAME_INTEGRATION") == "1",
        "set DUSK_RUN_GAME_INTEGRATION=1 to start two Dusklight clients",
    )
    def test_two_game_clients(self) -> None:
        game = Path(os.environ.get("DUSK_BIN", REPO / "build/linux-default-relwithdebinfo/dusklight"))
        rvz = Path(os.environ.get("DUSK_RVZ", DEFAULT_RVZ))
        mods = Path(os.environ.get("DUSK_MODS", REPO / "build/linux-default-relwithdebinfo/mods"))
        for dependency in (game, rvz, mods):
            self.assertTrue(dependency.exists(), f"missing integration dependency: {dependency}")

        mode = os.environ.get("DUSK_NETWORK_MODE", "local")
        if mode not in {"local", "cloudflared"}:
            self.fail(f"DUSK_NETWORK_MODE must be local or cloudflared, got {mode!r}")

        host_port = int(os.environ.get("DUSK_HOST_PORT", "39130"))
        client_port = int(os.environ.get("DUSK_CLIENT_PORT", "39131"))
        cloudflared: subprocess.Popen[str] | None = None
        access: subprocess.Popen[str] | None = None
        games: list[subprocess.Popen[str]] = []
        handles = []
        with tempfile.TemporaryDirectory(prefix="dusklight-multiplayer-") as temporary:
            root = Path(temporary)
            host_root = root / "host"
            client_root = root / "client"

            def game_args(mode_value: str, port: int) -> list[str]:
                return [
                    str(game),
                    "--backend", "null",
                    "--mods", str(mods),
                    "--log-level", "2",
                    "--stage", STAGE,
                    "--cvar", f"mod.{MOD_ID}.enabled=true",
                    "--cvar", f"mod.{MOD_ID}.mode={mode_value}",
                    "--cvar", f"mod.{MOD_ID}.host=127.0.0.1",
                    "--cvar", f"mod.{MOD_ID}.port={port}",
                    "--cvar", "mod.dev_twilitrealm_ao__mod.enabled=false",
                    "--cvar", "mod.dev_twilitrealm_shadow__mod.enabled=false",
                    "--cvar", "mod.com_example_mod.enabled=false",
                    "--cvar", "mod.dev_twilitrealm_window_demo.enabled=false",
                    "--cvar", "mod.com_twilitrealm_miku_link.enabled=false",
                    str(rvz),
                ]

            def start_game(name: str, args: list[str], runtime_root: Path) -> subprocess.Popen[str]:
                log_root = runtime_root / "data" / "TwilitRealm" / "Dusklight" / "logs"
                log_root.mkdir(parents=True)
                config_template = Path(
                    os.environ.get(
                        "DUSK_CONFIG_TEMPLATE",
                        Path.home() / ".local/share/TwilitRealm/Dusklight/config.json",
                    )
                )
                if config_template.exists():
                    shutil.copy2(config_template, log_root.parent / "config.json")
                log = (root / f"{name}.stdout.log").open("w")
                handles.append(log)
                environment = os.environ.copy()
                environment.update(
                    {
                        "XDG_DATA_HOME": str(runtime_root / "data"),
                        "XDG_CONFIG_HOME": str(runtime_root / "config"),
                        "XDG_CACHE_HOME": str(runtime_root / "cache"),
                        "SDL_AUDIODRIVER": "dummy",
                    }
                )
                process = subprocess.Popen(
                    args,
                    cwd=REPO,
                    env=environment,
                    stdout=log,
                    stderr=subprocess.STDOUT,
                    text=True,
                )
                games.append(process)
                return process

            try:
                host = start_game("host", game_args("host", host_port), host_root)
                wait_for_log(host_root, "multiplayer host listening", host)

                if mode == "cloudflared":
                    tunnel_config = os.environ.get("DUSK_CLOUDFLARED_CONFIG")
                    hostname = os.environ.get("DUSK_CLOUDFLARED_HOSTNAME")
                    binary = os.environ.get("CLOUDFLARED_BIN", "cloudflared")
                    self.assertTrue(tunnel_config and hostname, "set DUSK_CLOUDFLARED_CONFIG and DUSK_CLOUDFLARED_HOSTNAME")
                    cloudflared = subprocess.Popen(
                        [binary, "tunnel", "--no-autoupdate", "--config", tunnel_config, "run"],
                        stdout=subprocess.PIPE,
                        stderr=subprocess.STDOUT,
                        text=True,
                    )
                    access = subprocess.Popen(
                        [binary, "access", "tcp", "--hostname", hostname, "--url", f"127.0.0.1:{client_port}"],
                        stdout=subprocess.PIPE,
                        stderr=subprocess.STDOUT,
                        text=True,
                    )
                    wait_for_port(client_port, access)
                    client = start_game("client", game_args("client", client_port), client_root)
                else:
                    client = start_game("client", game_args("client", host_port), client_root)

                wait_for_log(host_root, "multiplayer client joined", host)
                wait_for_log(client_root, "multiplayer host accepted client", client)
                wait_for_log(client_root, "multiplayer remote player state received", client)
                wait_for_log(client_root, "multiplayer world snapshot applied", client)
                wait_for_log(client_root, "multiplayer remote player collision resolved", client)
            finally:
                stop_process(access)
                stop_process(cloudflared)
                for process in reversed(games):
                    stop_process(process)
                for handle in handles:
                    handle.close()


if __name__ == "__main__":
    unittest.main()
