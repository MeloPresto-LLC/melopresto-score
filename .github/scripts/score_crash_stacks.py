# Collects the stacks of the crashes of one fuzz run: core dumps on Linux (systemd-coredump),
# Windows Error Reporting dumps and event log entries on Windows.
import glob
import os
import subprocess
import sys

out = sys.argv[1]
os.makedirs(out, exist_ok=True)


def capture(name, *command):
    done = subprocess.run(list(command), capture_output=True, text=True, errors='replace')
    with open(os.path.join(out, name), 'w', encoding='utf-8') as stream:
        stream.write(done.stdout + done.stderr)


if sys.platform == 'win32':
    capture('events.txt', 'pwsh', '-NoProfile', '-Command',
            "Get-WinEvent -FilterHashtable @{LogName='Application'; Id=1000,1001,1002} -ErrorAction SilentlyContinue | "
            "Select-Object -First 300 | Format-List TimeCreated, Id, Message | Out-String -Width 300")
    debugger = r'C:\Program Files (x86)\Windows Kits\10\Debuggers\x64\cdb.exe'
    dumps = sorted(glob.glob(r'C:\dumps\*.dmp'))
    print(f'{len(dumps)} dumps, debugger present: {os.path.exists(debugger)}')
    for dump in dumps[:60] if os.path.exists(debugger) else []:
        capture(os.path.basename(dump) + '.stack.txt', debugger, '-z', dump, '-c', '.ecxr; kp 60; lm; q')
else:
    capture('coredumps.txt', 'sudo', 'coredumpctl', 'list', '--no-pager')
    capture('stacks.txt', 'sudo', 'coredumpctl', 'info', '--no-pager')
