#!/usr/bin/env python3
"""Real OpenCMR2 games through CMR2 Online, without a screen.

Two or more OpenCMR2 processes (the headless `stage_probe` of an OpenCMR2 build,
official or github.com/prbartosh/cmr2) go through the game's own network menus: the first hosts,
the others search and join. Each game knows only its own bridge ([net] peers,
LAN broadcast off), so they find and reach each other only through

    game -> cmr2online-bridge -> CMR2 Online server <- cmr2online-bridge <- game

and then drive 500 ticks of a stage. Passes when every game drove with every car
and every remote car moved on every machine. The host's bridge opens the room as
"host checks passwords", so this also covers the server's join checks.

  python3 tests/game_check.py --probe OPENCMR2_BUILD/tests/stage_probe \\
      --data GAME_DATA --bridge build/macos/bin/cmr2online-bridge \\
      (--server-exe cmr2-server-console.exe | --server HOST:PORT) [--players 3]

--server: a running CMR2 Online server (e.g. on a Windows PC of the LAN; macOS has
no server build). --direct: the same games over plain LAN, without the bridges
(to tell a game or data problem from a bridge problem).

The game data's own Configuration/GameInfo.rcf is copied into each game's profile
with the session name / password cleared and the network mode set to 8 (the probe
cannot type a password, and expects mode 8). The game data is only read.
"""
import argparse
import json
import os
from pathlib import Path
import shutil
import socket
import subprocess
import sys
import tempfile
import time


def free_udp_ports(n):
    socks = [socket.socket(socket.AF_INET, socket.SOCK_DGRAM) for _ in range(n)]
    try:
        for s in socks:
            s.bind(('127.0.0.1', 0))
        return [s.getsockname()[1] for s in socks]
    finally:
        for s in socks:
            s.close()


def wait_text(path, text, seconds, process):
    deadline = time.monotonic() + seconds
    while time.monotonic() < deadline:
        if path.exists() and text in path.read_text(errors='replace'):
            return True
        if process.poll() is not None:
            return False
        time.sleep(0.05)
    return False


def profile(user, data, game_port, peer):
    user.mkdir(parents=True)
    rcf = data / 'Configuration' / 'GameInfo.rcf'
    if rcf.exists():
        b = bytearray(rcf.read_bytes())
        if len(b) > 0x3980:
            b[0x3950:0x397a] = bytes(0x397a - 0x3950)  # session name and password
            b[0x3980] = 8                               # last network game mode
        (user / 'Configuration').mkdir()
        (user / 'Configuration' / 'GameInfo.rcf').write_bytes(bytes(b))
    (user / 'opencmr2.ini').write_text(
        f'[net]\nport={game_port}\npeers={peer}\nbroadcast=0\ntailscale=off\n')


def check_trace(trace, players):
    records = [json.loads(line) for line in trace.read_text().splitlines()] if trace.exists() else []
    positions = {}
    for r in records:
        if r['state'] == 8:
            for car in r['cars']:
                positions.setdefault(car['id'], set()).add(tuple(car['position']))
    remote = {car: len(seen) for car, seen in positions.items() if car != 0}
    ok = (len(records) == 500 and records[-1]['driving_tick'] > 0 and len(positions) == players
          and bool(remote) and min(remote.values()) >= 50)
    return ok, {'ticks': len(records), 'driving_ticks': records[-1]['driving_tick'] if records else 0,
                'cars': len(positions), 'distinct_remote_positions': remote}


def run(args, output):
    roles = ['host'] + [f'guest{i}' for i in range(1, args.players)]
    ports = free_udp_ports(1 + 2 * len(roles))
    server_port, game_ports, bridge_ports = ports[0], ports[1:1 + len(roles)], ports[1 + len(roles):]
    background, logs, games = [], [], []

    def start(cmd, log, **kw):
        logs.append(log.open('w'))
        p = subprocess.Popen(cmd, stdout=logs[-1], stderr=subprocess.STDOUT, **kw)
        return p

    try:
        server = args.server
        if not args.direct and args.server_exe:
            d = output / 'server'
            d.mkdir()
            exe = d / args.server_exe.name  # its ini is created next to it
            shutil.copy2(args.server_exe, exe)
            p = start([str(exe), '--port', str(server_port)], d / 'out.log', cwd=d)
            background.append(p)
            if not wait_text(d / 'out.log', 'listening on', 10, p):
                raise RuntimeError(f'the server did not start: {d / "out.log"}')
            server = f'127.0.0.1:{server_port}'
        for role, gport, bport in zip(roles, game_ports, bridge_ports):
            d = output / role
            d.mkdir()
            if args.direct:
                peer = f'127.0.0.1:{game_ports[0]}'
            else:
                peer = f'127.0.0.1:{bport}'
                p = start([str(args.bridge), '--config', str(d / 'none.ini'), '--server', server,
                           '--port', str(bport), '--game-port', str(gport), '--verbose',
                           '--log', str(d / 'bridge.log')], d / 'bridge-out.log')
                background.append(p)
                if not wait_text(d / 'bridge.log', 'bridge on', 10, p):
                    raise RuntimeError(f'the bridge of {role} did not start: {d / "bridge-out.log"}')
            profile(d / 'user', args.data, gport, peer)
        for role, gport in zip(roles, game_ports):
            d = output / role
            env = {k: v for k, v in os.environ.items() if not k.startswith('OPENCMR2_PROBE_')}
            env.update(OPENCMR2_HEADLESS='1', SDL_VIDEODRIVER='dummy', SDL_AUDIODRIVER='dummy',
                       XDG_DATA_HOME=str(d / 'user'),
                       OPENCMR2_PROBE_LAN_ROLE='host' if role == 'host' else 'guest',
                       OPENCMR2_PROBE_LAN_GUESTS=str(args.players - 1),
                       OPENCMR2_PROBE_LAN_SECONDS=str(args.seconds),
                       # main menu -> network -> Internet/LAN -> host (1) or join (0) -> ...
                       OPENCMR2_PROBE_CURSORS='0:3,33:2,60:0,53:%d,61:6,19:2,62:3' % (role == 'host'),
                       OPENCMR2_PROBE_EXPECT_CARS=str(args.players), OPENCMR2_PROBE_EXPECT_MODE='8',
                       OPENCMR2_PROBE_SESSION_NAME='CMR2 ONLINE TEST')
            games.append(start([str(args.probe), str(args.data), str(d / 'trace.jsonl'), '30', '500'],
                               d / 'run.log', env=env))
            if role == 'host':
                time.sleep(1)  # the host first, as players would
        failed = []
        for role, g in zip(roles, games):
            try:
                if g.wait(timeout=args.seconds + 30 + 15 * args.players):
                    failed.append(f'{role}: the probe failed ({output / role / "run.log"})')
            except subprocess.TimeoutExpired:
                failed.append(f'{role}: no end')
        report = {'server': server, 'direct': args.direct}
        for role in roles:
            ok, report[role] = check_trace(output / role / 'trace.jsonl', args.players)
            if not ok:
                failed.append(f'{role}: no complete {args.players}-car race')
        if 'probe: LAN guest ready' not in (output / 'host' / 'run.log').read_text(errors='replace'):
            failed.append('the host started without the guests being ready')
        report['failed'] = failed
        (output / 'report.json').write_text(json.dumps(report, indent=2) + '\n')
        for role in roles:
            print(f'{role}: {report[role]}')
        how = 'over plain LAN' if args.direct else 'through CMR2 Online'
        if failed:
            print('FAILED:\n  ' + '\n  '.join(failed))
            return 1
        print(f'OK: {args.players} OpenCMR2 games joined {how} and drove 500 ticks with {args.players} cars')
        return 0
    finally:
        for p in games + background:
            if p.poll() is None:
                p.terminate()
                try:
                    p.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    p.kill()
                    p.wait()
        for log in logs:
            log.close()


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--probe', type=Path, required=True, help="OpenCMR2's tests/stage_probe")
    ap.add_argument('--data', type=Path, required=True, help='the original game data')
    ap.add_argument('--bridge', type=Path, help='cmr2online-bridge')
    ap.add_argument('--server-exe', type=Path, help='cmr2-server-console, started on a free port')
    ap.add_argument('--server', help='a running CMR2 Online server, HOST:PORT')
    ap.add_argument('--direct', action='store_true', help='plain LAN, without bridges and server')
    ap.add_argument('--players', type=int, default=2, choices=range(2, 9))
    ap.add_argument('--seconds', type=int, default=60, help='wall time per game for the menus')
    ap.add_argument('--output', type=Path, help='a new folder for the logs (default: a temporary one)')
    args = ap.parse_args()
    if not args.direct and (not args.bridge or bool(args.server_exe) == bool(args.server)):
        ap.error('needs --bridge and one of --server-exe / --server (or --direct)')
    for name in ('probe', 'data', 'bridge', 'server_exe'):
        if getattr(args, name):
            setattr(args, name, getattr(args, name).resolve())
    if args.output:
        args.output = args.output.resolve()
        args.output.mkdir(parents=True)
        print(f'logs: {args.output}')
        return run(args, args.output)
    with tempfile.TemporaryDirectory(prefix='cmr2online-game-check-') as tmp:
        code = run(args, Path(tmp))
        if code:
            kept = Path(tempfile.mkdtemp(prefix='cmr2online-game-check-failed-'))
            shutil.copytree(tmp, kept, dirs_exist_ok=True)
            print(f'logs: {kept}')
        return code


if __name__ == '__main__':
    sys.exit(main())
