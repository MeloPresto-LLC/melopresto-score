# SPDX-License-Identifier: GPL-3.0-only
"""Exercise the compiled runner and audit file writes by CTest's children on Linux."""

import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile


def check_guard(executable, base):
    home = base / "home"
    project = home / "Developer/MeloPresto"
    logs = project / "logs"
    logs.mkdir(parents=True)
    alias = base / "alias"
    alias.symlink_to(project, target_is_directory=True)
    launch = base / "launch"
    launch.mkdir()
    scratch = base / "scratch"
    scratch.mkdir()
    output = base / "outputs"
    env = dict(os.environ, HOME=str(home), TMPDIR=str(scratch), GTEST_OUTPUT="xml:report.xml")
    env.pop("MELOPRESTO_TEST_OUTPUT_DIR", None)
    command = [executable, "--gtest_filter=Mei_Tests.mei_accid_01"]

    def run(cwd, destination=None, refuse=False, args=()):
        options = env.copy()
        if destination:
            options["MELOPRESTO_TEST_OUTPUT_DIR"] = str(destination)
        result = subprocess.run([*command, *args], cwd=cwd, env=options,
                                stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        if refuse:
            if result.returncode != 2 or "Score tests refused" not in result.stdout:
                sys.exit(f"Guard failed for {cwd}, output {destination}\n{result.stdout}")
        elif result.returncode:
            sys.exit(result.stdout)

    for directory in (home, project, logs, alias):
        run(directory, refuse=True)
        run(directory, output, refuse=True)
        run(launch, directory, refuse=True)
    run(launch, alias / "new-directory", refuse=True)
    if list(output.glob("score-tests-*")):
        sys.exit("Guard created output before rejecting the launch directory")
    run(launch)
    if list(scratch.iterdir()):
        sys.exit("Default run left scratch files behind")
    run(launch, output)
    run(launch, output, args=[f"--gtest_output=xml:{home}/report.xml"])
    runs = list(output.glob("score-tests-*"))
    if len(runs) != 2:
        sys.exit("Expected separate output directories for both invocations")
    for directory in runs:
        for name in ("report.xml", "accid-01.mscx", "accid-01.test.mei"):
            if not (directory / name).is_file():
                sys.exit(f"Missing test output {directory / name}")
    if list(launch.iterdir()) or set(home.rglob("*")) != {home / "Developer", project, logs}:
        sys.exit("Test wrote to its launch directory or original home")
    print("Verified cwd guard, default cleanup and isolated MEI round trips", flush=True)


def check_trace(traces, output):
    # -y prints the kernel-resolved path on the returned fd, even for openat,
    # symlinks and files subsequently removed. Ignore only the CTest parent
    # (its own Testing/ logs are build metadata) and device I/O.
    seen_output = False
    for trace in traces:
        with trace.open(errors="replace") as stream:
            cwd = None
            for line in stream:
                if re.match(r'execve\(".*?/ctest",', line):
                    break
                if line.startswith(("open(", "openat(", "openat2(", "creat(")):
                    if not re.search(r'O_WRONLY|O_RDWR|O_CREAT|O_TRUNC|^creat\(', line):
                        continue
                    opened = re.search(r' = \d+<(.+)>\s*$', line)
                    if not opened:
                        sys.exit(f"Cannot resolve writable file in {trace}: {line}")
                    path = Path(opened.group(1))
                elif line.startswith(("chdir(", "rename", "link", "symlink", "truncate(")):
                    # For move/link syscalls the last pathname is the destination.
                    names = re.findall(r'"([^"]*)"', line)
                    path = Path(names[-1])
                    if not path.is_absolute():
                        dirs = re.findall(r'<(/[^>]+)>', line.split('"')[-3])
                        parent = Path(dirs[-1]) if dirs else cwd
                        if not parent:
                            sys.exit(f"Unresolved relative destination in {trace}: {line}")
                        path = parent / path
                    path = path.resolve()
                    if line.startswith("chdir("):
                        cwd = path
                        continue
                else:
                    continue
                if path in (Path("/dev/null"), Path("/dev/tty"), Path("/dev/zero")):
                    continue
                if output not in path.parents:
                    sys.exit(f"Test wrote outside {output}: {line}")
                seen_output |= path.name == "test-results"
    if not seen_output:
        sys.exit("No GoogleTest report observed in the syscall trace")


def main():
    with tempfile.TemporaryDirectory(prefix="score-check-") as temp:
        base = Path(temp).resolve()
        output = base / "outputs"
        # GCC coverage writes at process exit, including on rejected launches.
        coverage = output / "coverage"
        os.environ["GCOV_PREFIX"] = str(coverage)
        executable = next(path for path in Path.cwd().rglob("iex_mei_tests") if path.is_file())
        check_guard(executable, base)
        env = dict(os.environ, MELOPRESTO_TEST_OUTPUT_DIR=str(output))
        command = ["strace", "-ff", "-y", "-s", "4096", "-e", "status=successful",
                   "-e", "trace=execve,chdir,open,openat,openat2,creat,truncate,"
                   "rename,renameat,renameat2,link,linkat,symlink,symlinkat", "-o", str(base / "trace"),
                   "ctest", "--no-tests=error", "-V"]
        result = subprocess.run(command, env=env)
        check_trace(base.glob("trace.*"), output)
        # Return coverage metadata to lcov only after the test processes exit.
        build_coverage = coverage / Path.cwd().relative_to("/")
        if build_coverage.is_dir():
            for data in build_coverage.rglob("*.gcda"):
                shutil.copyfile(data, Path.cwd() / data.relative_to(build_coverage))
        sys.exit(result.returncode)


if __name__ == "__main__":
    main()
