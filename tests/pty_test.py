#!/usr/bin/env python3
"""Interactive PTY test suite for cpp-sh (signals, job control, line editor)."""

import fcntl
import os
import pty
import re
import select
import subprocess
import sys
import tempfile
import termios
import time


def main() -> int:
    shell_bin = os.path.abspath(sys.argv[1] if len(sys.argv) > 1 else "./build/cpp-sh")
    repo_root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

    with tempfile.TemporaryDirectory() as tmp_home:
        env = os.environ.copy()
        env["HOME"] = tmp_home

        master, slave = pty.openpty()

        def setup_ctty() -> None:
            os.setsid()
            fcntl.ioctl(slave, termios.TIOCSCTTY, 0)

        proc = subprocess.Popen(
            [shell_bin],
            cwd=repo_root,
            env=env,
            stdin=slave,
            stdout=slave,
            stderr=slave,
            close_fds=True,
            preexec_fn=setup_ctty,
        )
        os.close(slave)

        def read_until_idle(timeout: float = 0.5) -> str:
            buf = b""
            deadline = time.time() + timeout
            while time.time() < deadline:
                r, _, _ = select.select([master], [], [], 0.05)
                if r:
                    try:
                        chunk = os.read(master, 4096)
                        if not chunk:
                            break
                        buf += chunk
                        deadline = time.time() + 0.15
                    except OSError:
                        break
            return buf.decode(errors="replace")

        def send(data: str) -> None:
            os.write(master, data.encode())

        def send_line(cmd: str) -> None:
            send(cmd + "\n")

        passed = 0

        def check(name: str, cond: bool, detail: str = "") -> None:
            nonlocal passed
            if not cond:
                proc.kill()
                os.close(master)
                raise AssertionError(f"[FAIL] {name}: {detail}")
            print(f"[PASS] {name}")
            passed += 1

        try:
            # 1. Interactive prompt
            out = read_until_idle(0.5)
            check("interactive prompt rendered", "cpp-sh" in out, repr(out))

            # 2. Line editor: Up-arrow recalls previous command
            send_line("echo history_ok_token")
            out = read_until_idle(0.5)
            check("initial echo command", "history_ok_token" in out, repr(out))

            send("\x1b[A\r")  # Up arrow + Enter
            out = read_until_idle(0.5)
            check("up-arrow history recall", "history_ok_token" in out, repr(out))

            # 3. Line editor: Backspace and Ctrl+A / Ctrl+E editing
            send("echo xy\x7f\x7fab")  # backspace twice -> "echo ab"
            send("\r")
            out = read_until_idle(0.5)
            check("backspace editing", re.search(r"(?m)^ab\r?$", out) is not None, repr(out))

            send(" world\x01echo\x05!\r")  # Ctrl+A insert "echo", Ctrl+E append "!"
            out = read_until_idle(0.5)
            check("Ctrl+A/Ctrl+E cursor movement", "world!" in out, repr(out))

            # 4. Line editor: Ctrl+C cancels current line
            send("should_not_run\x03")
            out = read_until_idle(0.4)
            check("Ctrl+C cancels edit line", "^C" in out and proc.poll() is None, repr(out))

            # 5. Nested cpp-sh -c pipeline (regression check for SIGTTOU race)
            for i in range(5):
                send_line(f'{shell_bin} -c "ls -la | wc -l"' if " " not in shell_bin else f'"{shell_bin}" -c "ls -la | wc -l"')
                out = read_until_idle(0.8)
                check(
                    f"nested -c pipeline ({i + 1}/5)",
                    "Stopped" not in out and re.search(r"\b\d+\b", out) is not None,
                    repr(out),
                )

            # 6. Glob expansion inside pipeline
            send_line("ls src/*.cpp | wc -l")
            out = read_until_idle(0.6)
            check("globbing in pipeline", "Stopped" not in out and re.search(r"\b\d+\b", out) is not None, repr(out))

            # 7. Logical chaining & stderr redirection interactively
            send_line("false && echo BAD || echo CHAIN_OK")
            out = read_until_idle(0.5)
            check("interactive && / || chaining", "CHAIN_OK" in out and "BAD" not in out.splitlines()[-2:], repr(out))

            # 8. Ctrl+C kills foreground child without killing shell
            send_line("sleep 30")
            time.sleep(0.25)
            send("\x03")
            read_until_idle(0.5)
            check("shell survives foreground SIGINT", proc.poll() is None)

            send_line("echo alive_after_sigint")
            out = read_until_idle(0.5)
            check("responsive after SIGINT", "alive_after_sigint" in out, repr(out))

            # 9. Ctrl+Z stops foreground job, jobs / bg / fg work
            send_line("sleep 1")
            time.sleep(0.2)
            send("\x1a")
            out = read_until_idle(0.5)
            check("Ctrl+Z stops foreground job", "Stopped" in out, repr(out))

            send_line("jobs")
            out = read_until_idle(0.4)
            check("jobs shows Stopped", "Stopped" in out and "sleep 1" in out, repr(out))

            send_line("bg %1")
            out = read_until_idle(0.4)
            check("bg resumes stopped job", "[1]+" in out and "sleep 1" in out, repr(out))

            def read_until_prompt(timeout: float = 3.0) -> str:
                buf = b""
                deadline = time.time() + timeout
                while time.time() < deadline:
                    r, _, _ = select.select([master], [], [], 0.05)
                    if r:
                        try:
                            chunk = os.read(master, 4096)
                            if not chunk:
                                break
                            buf += chunk
                            text = buf.decode(errors="replace")
                            if "cpp-sh" in text and text.rstrip().endswith("$"):
                                return text
                        except OSError:
                            break
                return buf.decode(errors="replace")

            send_line("fg %1")
            fg_out = read_until_prompt(3.0)
            check("fg waited and returned prompt", "cpp-sh" in fg_out, repr(fg_out))

            send_line("echo after_fg")
            out = read_until_idle(0.4)
            check("fg completes and reclaims terminal", re.search(r"(?m)^after_fg\r?$", out) is not None, repr(out))

            # 10. Async SIGCHLD reaping & Done notification
            send_line("sleep 0.2 &")
            out = read_until_prompt(1.5)
            check("background job started", "[1]" in out, repr(out))
            time.sleep(0.45)
            send_line("")
            out = read_until_idle(0.4)
            check("async SIGCHLD Done notification", "Done" in out, repr(out))

            # 11. Clean exit and history persistence
            send_line("exit 0")
            rc = proc.wait(timeout=2)
            os.close(master)
            check("clean exit code 0", rc == 0, f"rc={rc}")

            hist_file = os.path.join(tmp_home, ".cppsh_history")
            check("history file persisted", os.path.exists(hist_file) and os.path.getsize(hist_file) > 0)
        finally:
            if proc.poll() is None:
                proc.kill()
                proc.wait(timeout=2)
            try:
                os.close(master)
            except OSError:
                pass

    print(f"\nPTY Summary: {passed} passed, 0 failed")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
