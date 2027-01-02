"""Opt-in, local-only smoke on clean staged games. See README; default only checks the plan."""
import argparse
import ctypes as C
import os
from pathlib import Path
import re
import subprocess as sp
import time

HERE = Path(__file__).resolve().parent


def require(ok, message):
    if not ok:
        raise SystemExit(message)


def own_job():
    # Put this driver itself in a non-inherited kill-on-close job before spawning
    # anything. Keep the handle until Python exits, including on guard interruption.
    k = C.WinDLL('kernel32', use_last_error=True)
    k.CreateJobObjectW.restype = C.c_void_p
    h = C.c_void_p(k.CreateJobObjectW(None, None))
    limits = C.create_string_buffer(144 if C.sizeof(C.c_void_p) == 8 else 112)
    C.c_uint32.from_buffer(limits, 16).value = 0x2000
    require(h.value and k.SetInformationJobObject(h, 9, limits, len(limits)) and
            k.AssignProcessToJobObject(h, C.c_void_p(-1)), 'Cannot isolate children')


def launch_env(i, base, config):
    env = dict(base, TWOFLY_LAN=config, GTA2_NET_AUTO='host' if i == 1 else 'join',
               GTA2_NET_PROTO='lan', GTA2_NET_NAME=f'Pilot{i}', GTA2_TEST='1',
               GTA2_TEST_VOLUME='0', GTA2_NOUPDATE='1', GTA2_SYNCPROBE='100')
    if i == 1:
        env.update(GTA2_NET_MAP='4', GTA2_NET_TYPE='points', GTA2_NET_LIMIT='20000',
                   GTA2_NET_BOTS='0', GTA2_NET_COPS='0', GTA2_NET_TIME='0')
    else:
        env['GTA2_NET_JOIN'] = 'lan:10.77.0.1'
    return env


def wait_for(test, seconds, failure):
    end = time.monotonic() + seconds
    while not test():
        require(time.monotonic() < end, failure)
        time.sleep(.25)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--formats', nargs='+', choices=['game','single'], default=['game','single'])
    p.add_argument('--run', action='store_true')
    p.add_argument('--stage', type=Path)
    p.add_argument('--broker', type=Path)
    a = p.parse_args()
    count = len(a.formats)
    require(count in (2,3), 'Specify two or three formats')
    if not a.run:
        for i, fmt in enumerate(a.formats, 1):
            env = launch_env(i, {}, '')
            print(fmt, '-N', env['GTA2_NET_AUTO'], '(plan only)')
        return
    require(a.stage and a.broker and a.broker.is_file(), 'Supply staged games and local test broker')
    work = next((x for x in HERE.parents if x.name == 'work'), None)
    root = a.stage.resolve(strict=True)
    require(work and root.is_relative_to(work / 'tmp') and root.name.startswith('party-game-'), 'Not scratch')
    require(not any(f.is_symlink() or f.is_junction() for f in root.rglob('*')), 'Linked stage')
    require(not any(root.rglob('*.log')) and not any(root.rglob('gta2-*.ini')), 'Need fresh fixtures')
    for i, fmt in enumerate(a.formats, 1):
        d = root / str(i)
        require((d/'GTA2').is_dir() and ((d/'GTA2.exe').is_file() if fmt == 'single' else
                (d/'GTA2/gta2.exe').is_file() and (d/'GTA2/dplayx.dll').is_file()), 'Missing fixture')
    own_job()
    base = {k:v for k,v in os.environ.items() if not k.startswith(('GTA2_', 'TWOFLY_', 'STEAM'))}
    base.update(TEMP=str(root), TMP=str(root), TMPDIR=str(root))
    def ps(script, args, env):
        result = sp.run(['powershell','-NoProfile','-ExecutionPolicy','Bypass','-File',HERE/script,*args],
                        cwd=root, env=env, capture_output=True, timeout=40, creationflags=sp.CREATE_NO_WINDOW)
        require(not result.returncode, 'Test helper failed: '+script)
        return result.stdout.decode(errors='replace')
    # One local test process runs all cores and the fake service. Separate anonymous
    # pipe, never stdout or a rendezvous file: each launch has private credentials.
    import msvcrt
    rd, wr = os.pipe()
    handle = msvcrt.get_osfhandle(wr)
    os.set_handle_inheritable(handle, True)
    si = sp.STARTUPINFO()
    si.lpAttributeList = {'handle_list': [handle]}
    core = sp.Popen([a.broker.resolve(), root, str(handle), str(count)], startupinfo=si,
                    cwd=root, env=base, stdin=sp.PIPE, creationflags=sp.CREATE_NO_WINDOW)
    os.close(wr)
    logs, pids = [], []
    with os.fdopen(rd, 'r') as pipe:
        try:
            for i, fmt in enumerate(a.formats, 1):
                d = root / str(i)
                game = d/'GTA2'
                log = (game if fmt == 'game' else d/'test-saves')/'gta2-online.log'
                logs.append(log)
                launch = {}
                for _ in range(2):
                    key, _, value = pipe.readline().strip().partition('=')
                    require(key in ('TWOFLY_LAN', 'TWOFLY_LAN_PID') and value, 'Invalid core launch')
                    launch[key] = value
                require(launch.get('TWOFLY_LAN_PID') == str(core.pid) and 'TWOFLY_LAN' in launch, 'Wrong broker')
                env = launch_env(i, base, launch['TWOFLY_LAN'])
                env.update(launch)
                for key in ('USERPROFILE', 'LOCALAPPDATA', 'APPDATA', 'TEMP', 'TMP', 'TMPDIR', 'HOME'):
                    env[key] = str(d)
                result = ps('gta2.ps1',['start','-Exe',fmt,'-GameArgs','-N','-GameDir',game],env)
                match = re.search(r'pid (\d+)', result)
                require(match, 'No game PID')
                pids.append(match[1])
                marker = 'session: hosting' if i == 1 else 'session: joined'
                wait_for(lambda: log.exists() and marker in log.read_text(errors='replace'), 40, 'Lobby timeout')
                text = log.read_text(errors='replace')
                require('LAN PARTY of TwoFly' in text and 'gta2-online 0.4.98 loaded' in text, 'Wrong build or route')
                print(fmt, marker)
            ps('gta2.ps1',['cmd','-GameDir',root/'1/GTA2','-Proc',pids[0],'-Title','Network GTA2','-Id','1021'],base)
            wait_for(lambda: all(len(re.findall(r'sync: frame \d+ ', f.read_text(errors='replace'))) >= 8 for f in logs), 100, 'Match timeout')
            merged = root/'sync.log'
            merged.write_bytes(b'\n'.join(f.read_bytes() for f in logs))
            report = ps('synccheck.ps1',['-Log',merged,'-Pids',','.join(pids)],base)
            checkpoints = re.search(r'in sync for (\d+) checkpoints',report)
            require(checkpoints and int(checkpoints[1]) >= 5, 'Insufficient sync evidence')
            print('PASS shared checkpoints:', checkpoints[1])
            if count == 3:
                core.stdin.write(b'D')
                core.stdin.flush()
                wait_for(lambda: 'session: host lost' in logs[2].read_text(errors='replace'), 30, 'Guest still connected')
            core.stdin.write(b'Q')
            core.stdin.flush()
            require(core.wait(timeout=15) == 0, 'Core teardown failed')
        finally:
            if core.poll() is None:
                core.terminate()
                core.wait(timeout=5)


if __name__ == '__main__':
    main()