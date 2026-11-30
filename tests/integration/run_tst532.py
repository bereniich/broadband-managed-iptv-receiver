#!/usr/bin/env python3
"""Runner of TST-532: the same ws_client script against the mock and the real middleware (Section 5.4.3).

TST-532 (Section 3.6; Section 2.2.7 rule 4) runs tests/integration/tst532_script.json against
(a) the mock middleware of WP-APP (webui/mock/, CFG-MOCK side) and (b) CFG-MW (P2 dtv-middleware with
P3 headend and P4 mw_server). Step 1: every command of Section 3.6.2 with valid inputs and the IN-07
inputs, `play` of all 4 services, `set_key` K3 for svc-3. Step 2: tests/tools/contract_check.py on all
recorded messages. Expected: no error for (a) and (b), and the same sequence of message types and
`state` values (session numbers and times may differ).

Usage (Python standard library only, NFR-11), from any directory:
  tests/integration/run_tst532.py --side mock|real [--build build] [--out DIR] [--evidence]
  tests/integration/run_tst532.py --compare MOCK.jsonl REAL.jsonl

  --side mock   starts webui/mock/mock_middleware.py --content content/svc-1.ts on 127.0.0.1:8090
  --side real   starts P4, P3 and P2 with the commands of scripts/start.sh (server/config.json,
                middleware/main/middleware.json), without Chromium
  --out DIR     directory for the recording <side>.jsonl and the client output (default: a new
                temporary directory)
  --evidence    writes the evidence to tests/evidence/TST-532/<date>_<commit8>_<side>_testout.txt and
                <date>_<commit8>_<side>.jsonl (the recording holds the key of `set_key` only masked,
                "3A7F…", see ws_client.py); refused for a modified working tree (Section 5.1.7)
  --compare     compares two recordings (step 2, last expected result) and prints both sequences when
                they differ; with --evidence the result goes to <date>_<commit8>_compare_testout.txt

Each side passes when every expectation of the script is met (ws_client.py exit code 0) and
contract_check.py --kind ws reports no error. Needs free TCP ports 8080, 8081 and 8090 (and UDP 5004 for
the real side); a browser connected to 127.0.0.1:8090 would take over the session (REQ-57), so none
may run. The exit code is 0 if the side (or the comparison) passed, 1 otherwise, 2 for a usage error.
"""

import argparse
import datetime
import json
import os
import socket
import subprocess
import sys
import tempfile
import time

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), '..', '..'))
SCRIPT = os.path.join(ROOT, 'tests', 'integration', 'tst532_script.json')
TOOLS = os.path.join(ROOT, 'tests', 'tools')
PORTS = {'mw_server': 8080, 'headend': 8081, 'dtv-middleware': 8090, 'mock': 8090}


def port_open(port, timeout_s=5.0):
    end = time.monotonic() + timeout_s
    while time.monotonic() < end:
        with socket.socket() as s:
            s.settimeout(0.2)
            if s.connect_ex(('127.0.0.1', port)) == 0:
                return True
        time.sleep(0.1)
    return False


def start(name, args, log):
    """Starts one process from the repository root and waits until its TCP port is open."""
    out = open(log, 'w')
    proc = subprocess.Popen(args, cwd=ROOT, stdout=out, stderr=subprocess.STDOUT)
    if not port_open(PORTS[name]):
        proc.terminate()
        sys.exit(f'run_tst532: {name} did not open TCP port {PORTS[name]}')
    return proc


def stop(procs):
    for proc in reversed(procs):       # P2 first: its orderly stop sends POST /stop (REQ-70)
        proc.terminate()
        try:
            proc.wait(timeout=5)
        except subprocess.TimeoutExpired:
            proc.kill()


def sequence(path):
    """Sequence of message types and state values of the received text frames of a recording."""
    seq = []
    with open(path) as f:
        for line in f:
            frame = json.loads(line)
            if frame['dir'] != 'recv' or frame['kind'] != 'text':
                continue
            msg = json.loads(frame['text'])
            if msg.get('type') == 'response':
                seq.append('response ok' if msg.get('ok') else f"response error {msg['error']['code']}")
            elif msg.get('name') == 'session_state':
                d = msg['data']
                seq.append(f"session_state {d.get('state')} reason={d.get('reason')} protected={d.get('protected')}")
            else:
                seq.append(f"event {msg.get('name')}")
    return seq


def compare(a, b):
    sa, sb = sequence(a), sequence(b)
    lines = [f'mock: {a} ({len(sa)} messages)', f'real: {b} ({len(sb)} messages)']
    if sa == sb:
        lines += [f'  {s}' for s in sa] + ['PASS: the same sequence of message types and state values']
        return 0, lines
    lines.append('FAIL: the sequences differ')
    for i in range(max(len(sa), len(sb))):
        x = sa[i] if i < len(sa) else '-'
        y = sb[i] if i < len(sb) else '-'
        lines.append(f"{'  ' if x == y else '! '}{i + 1:3} {x}  |  {y}")
    return 1, lines


def commit8():
    return subprocess.run(['git', 'rev-parse', 'HEAD'], cwd=ROOT, capture_output=True, text=True).stdout[:8]


def evidence_prefix():
    status = subprocess.run(['git', 'status', '--porcelain'], cwd=ROOT, capture_output=True, text=True).stdout
    if status.strip():
        sys.exit('run_tst532: --evidence refused: the working tree is modified (Section 5.1.7)')
    directory = os.path.join(ROOT, 'tests', 'evidence', 'TST-532')
    os.makedirs(directory, exist_ok=True)
    return os.path.join(directory, f'{datetime.date.today().isoformat()}_{commit8()}_')


def run_side(side, build, out_dir):
    logs = os.path.join(ROOT, 'logs')
    os.makedirs(logs, exist_ok=True)
    procs = []
    try:
        if side == 'mock':
            procs.append(start('mock', [sys.executable, os.path.join('webui', 'mock', 'mock_middleware.py'),
                                        '--content', os.path.join('content', 'svc-1.ts')],
                               os.path.join(out_dir, 'mock_middleware.txt')))
        else:
            procs.append(start('mw_server', [os.path.join(build, 'bin', 'mw_server'), '--config', 'server/config.json'],
                               os.path.join(logs, 'mw_server.out')))
            procs.append(start('headend', [os.path.join(build, 'bin', 'headend'), '--config', 'server/config.json'],
                               os.path.join(logs, 'headend.out')))
            procs.append(start('dtv-middleware', [os.path.join(build, 'bin', 'dtv-middleware'),
                                                  '--config', 'middleware/main/middleware.json'],
                               os.path.join(logs, 'middleware.out')))
        record = os.path.join(out_dir, f'{side}.jsonl')
        client = subprocess.run([sys.executable, '-I', os.path.join(TOOLS, 'ws_client.py'), '--script', SCRIPT,
                                 '--record', record], capture_output=True, text=True, timeout=180)
    finally:
        stop(procs)
    contract = subprocess.run([sys.executable, '-I', os.path.join(TOOLS, 'contract_check.py'), '--kind', 'ws', record],
                              capture_output=True, text=True)
    ok = client.returncode == 0 and contract.returncode == 0
    lines = [f'TST-532 side {side}, commit {commit8()}, script tests/integration/tst532_script.json',
             '--- step 1: ws_client.py', client.stdout.rstrip(), client.stderr.rstrip(),
             '--- step 2: contract_check.py --kind ws', contract.stdout.rstrip(), contract.stderr.rstrip(),
             f"{'PASS' if ok else 'FAIL'}: side {side}"]
    return (0 if ok else 1), [l for l in lines if l], record


def main():
    parser = argparse.ArgumentParser(description='TST-532 runner (mock and real middleware)')
    parser.add_argument('--side', choices=('mock', 'real'))
    parser.add_argument('--compare', nargs=2, metavar=('MOCK', 'REAL'))
    parser.add_argument('--build', default=os.path.join(ROOT, 'build'))
    parser.add_argument('--out')
    parser.add_argument('--evidence', action='store_true')
    args = parser.parse_args()
    if bool(args.side) == bool(args.compare):
        parser.error('give either --side or --compare')
    prefix = evidence_prefix() if args.evidence else None

    if args.compare:
        code, lines = compare(*args.compare)
        if prefix:
            with open(prefix + 'compare_testout.txt', 'w') as f:
                f.write('\n'.join(lines) + '\n')
    else:
        out_dir = args.out or tempfile.mkdtemp(prefix='tst532_')
        os.makedirs(out_dir, exist_ok=True)
        code, lines, record = run_side(args.side, args.build, out_dir)
        lines.append(f'recording: {record}')
        if prefix:
            with open(prefix + f'{args.side}_testout.txt', 'w') as f:
                f.write('\n'.join(lines) + '\n')
            with open(record) as src, open(prefix + f'{args.side}.jsonl', 'w') as dst:
                dst.write(src.read())
    print('\n'.join(lines))
    return code


if __name__ == '__main__':
    sys.exit(main())
