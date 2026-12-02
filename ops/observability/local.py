#!/usr/bin/env python3
"""Run Ayotbi's loopback-only observability services for the macOS login user."""

import argparse
from datetime import datetime, timedelta, timezone
import json
import os
from pathlib import Path
import plistlib
import secrets
import shutil
import subprocess
import sys
import tempfile
import time
from urllib.error import URLError
from urllib.request import urlopen

ROOT = Path.home() / "Library/Application Support/Ayotbi/Observability"
AGENTS = Path.home() / "Library/LaunchAgents"
DOMAIN = f"gui/{os.getuid()}"
LABEL = "com.whizzkid.ayotbi.observability."
SERVICES = ("loki", "grafana", "alloy", "heartbeat")
LOKI_FREE_DISK_BYTES = 512 * 1024 * 1024


def write_private(path, data):
    with tempfile.NamedTemporaryFile(dir=path.parent, delete=False) as temp:
        temp.write(data)
    os.replace(temp.name, path)


def require_binary(*names):
    for name in names:
        if executable := shutil.which(name):
            return executable
        for prefix in (ROOT / "tools/bin", "/opt/homebrew/bin", "/usr/local/bin"):
            candidate = Path(prefix) / name
            if candidate.is_file() and os.access(candidate, os.X_OK):
                return str(candidate)
    raise SystemExit(f"Install the Homebrew formula for {names[0]} first.")


def agent_plist(service):
    return AGENTS / f"{LABEL}{service}.plist"


def loaded(service):
    return subprocess.run(
        ["/bin/launchctl", "print", f"{DOMAIN}/{LABEL}{service}"],
        stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, check=False,
    ).returncode == 0


def stop(service):
    if not loaded(service):
        return

    subprocess.run(["/bin/launchctl", "bootout", f"{DOMAIN}/{LABEL}{service}"], check=True)
    deadline = time.monotonic() + 10
    while loaded(service):
        if time.monotonic() >= deadline:
            raise SystemExit(f"{service} did not unload from launchd.")
        time.sleep(0.1)


def bootstrap(args):
    source = Path(__file__).resolve().parent
    binaries = {service: require_binary(service) for service in SERVICES[:3]}
    grafana_home = Path(binaries["grafana"]).resolve().parent.parent / "share/grafana"
    if not (grafana_home / "conf/defaults.ini").is_file():
        raise SystemExit(f"Grafana defaults.ini was not found in {grafana_home}.")

    os.umask(0o077)
    ROOT.mkdir(parents=True, exist_ok=True)
    ROOT.chmod(0o700)
    AGENTS.mkdir(parents=True, exist_ok=True)
    for folder in ("loki", "alloy", "grafana", "services", "heartbeats", "dashboards", "provisioning"):
        (ROOT / folder).mkdir(exist_ok=True)
    for folder in ("plugins", "datasources", "alerting", "dashboards"):
        (ROOT / "provisioning" / folder).mkdir(exist_ok=True)
    for filename in ("loki.yaml", "config.alloy", "local.py"):
        write_private(ROOT / filename, (source / filename).read_bytes())
    for folder in ("provisioning", "dashboards"):
        if (source / folder).is_dir():
            shutil.copytree(source / folder, ROOT / folder, dirs_exist_ok=True)

    password_path = ROOT / "grafana-admin-password"
    if not password_path.exists():
        write_private(password_path, (secrets.token_urlsafe(27) + "\n").encode())
    grafana_ini = ROOT / "grafana.ini"
    write_private(grafana_ini, ("[security]\nadmin_password = "
                               + password_path.read_text().strip() + "\n").encode())
    total_bytes = shutil.disk_usage(ROOT).total
    wal_disk_limit = max(0.5, 1 - LOKI_FREE_DISK_BYTES / total_bytes)
    env = {
        "AYOTBI_OBSERVABILITY_HOME": str(ROOT),
        "AYOTBI_LOKI_DISK_FULL_THRESHOLD": f"{wal_disk_limit:.9f}",
        "AYOTBI_ASSIST_LOG_DIR": str(args.assistant_logs.expanduser().resolve()),
        "AYOTBI_OLLAMA_LOG": str(args.ollama_log.expanduser().resolve()),
        "AYOTBI_OLLAMA_TIMEZONE": args.ollama_timezone,
    }
    grafana_env = {
        "GF_SERVER_HTTP_ADDR": "127.0.0.1",
        "GF_SERVER_HTTP_PORT": "3000",
        "GF_PATHS_DATA": str(ROOT / "grafana"),
        "GF_PATHS_LOGS": str(ROOT / "services"),
        "GF_PATHS_PROVISIONING": str(ROOT / "provisioning"),
        "GF_ANALYTICS_REPORTING_ENABLED": "false",
        "GF_ANALYTICS_CHECK_FOR_UPDATES": "false",
        "GF_ANALYTICS_CHECK_FOR_PLUGIN_UPDATES": "false",
    }
    commands = {
        "loki": [binaries["loki"], f"-config.file={ROOT / 'loki.yaml'}", "-config.expand-env=true"],
        "alloy": [binaries["alloy"], "run", "--server.http.listen-addr=127.0.0.1:12345",
                  "--disable-reporting", "--stability.level=experimental", f"--storage.path={ROOT / 'alloy'}", str(ROOT / "config.alloy")],
        "grafana": [binaries["grafana"], "server", "--homepath", str(grafana_home), "--config", str(grafana_ini)],
        "heartbeat": [sys.executable, str(ROOT / "local.py"), "heartbeat"],
    }
    for service in reversed(SERVICES):
        stop(service)

    for service, command in commands.items():
        plist = {
            "Label": LABEL + service,
            "ProgramArguments": command,
            "WorkingDirectory": str(ROOT / service) if service in ("loki", "alloy", "grafana") else str(ROOT),
            "RunAtLoad": True,
            "EnvironmentVariables": env | (grafana_env if service == "grafana" else {}),
        }
        if service == "heartbeat":
            plist["StartInterval"] = 60
        else:
            # The runtimes already expose health and query endpoints. Avoid unbounded duplicate stdout files.
            plist["KeepAlive"] = True
        write_private(agent_plist(service), plistlib.dumps(plist))
        subprocess.run(["/bin/launchctl", "bootstrap", DOMAIN, str(agent_plist(service))], check=True)


def heartbeat():
    now = datetime.now(timezone.utc)
    directory = ROOT / "heartbeats"
    file = directory / f"pulse-{now:%Y-%m-%d}.jsonl"
    os.umask(0o077)
    with file.open("a", encoding="utf-8") as stream:
        free_disk = shutil.disk_usage(ROOT)
        loki_bytes = 0
        for path in (ROOT / "loki").rglob("*"):
            try:
                if path.is_file():
                    loki_bytes += path.stat().st_size
            except FileNotFoundError:
                continue  # Loki can expire a chunk between discovery and sizing.
        stream.write(json.dumps({
            "ts": now.isoformat(), "stage": "collector_heartbeat",
            "disk_free_bytes": free_disk.free, "loki_bytes": loki_bytes,
        }) + "\n")
    oldest = f"pulse-{now - timedelta(days=7):%Y-%m-%d}.jsonl"
    for previous in directory.glob("pulse-*.jsonl"):
        if previous.name < oldest:
            previous.unlink()


def status():
    endpoints = {
        "grafana": "http://127.0.0.1:3000/api/health",
        "loki": "http://127.0.0.1:3100/ready",
        "alloy": "http://127.0.0.1:12345/-/ready",
    }
    for service, url in endpoints.items():
        try:
            with urlopen(url, timeout=2) as response:
                print(f"{service}: {response.status} ({url})")
        except (URLError, TimeoutError):
            state = "loaded, not ready" if loaded(service) else "stopped"
            print(f"{service}: {state} ({url})")
    for name in ("loki", "alloy"):
        directory = ROOT / name
        if directory.is_dir():
            subprocess.run(["/usr/bin/du", "-sh", str(directory)], check=False)
    usage = shutil.disk_usage(ROOT if ROOT.exists() else Path.home())
    print(f"Available disk: {usage.free // (1024 * 1024)} MiB")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("command", choices=("install", "status", "stop", "heartbeat"))
    parser.add_argument("--assistant-logs", type=Path, default=Path.home() / "Library/Logs/Ayotbi/assistant")
    parser.add_argument("--ollama-log", type=Path, default=Path.home() / ".ollama/logs/ayotbi-serve.log")
    parser.add_argument("--ollama-timezone", default="Asia/Seoul")
    args = parser.parse_args()
    if args.command == "install":
        bootstrap(args)
    elif args.command == "stop":
        for service in reversed(SERVICES):
            stop(service)
            agent_plist(service).unlink(missing_ok=True)
    elif args.command == "status":
        status()
    else:
        heartbeat()


if __name__ == "__main__":
    main()
