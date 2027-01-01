#!/usr/bin/env python3
"""Uses the shell through a real terminal. Usage: tests/terminal.py ./shell"""
import os
import pty
import re
import select
import shutil
import sys
import tempfile
import time

SHELL = os.path.realpath(sys.argv[1])
UP, LEFT, HOME, DELETE, WORD_LEFT = "\033[A", "\033[D", "\033[H", "\033[3~", "\033b"
failures = 0


class Terminal:
    """A shell in a terminal, with its own empty home directory."""

    def __init__(self, home=None):
        self.home = home or os.path.realpath(tempfile.mkdtemp())
        self.pid, self.file = pty.fork()
        if self.pid == 0:
            os.chdir(self.home)
            path = os.environ["PATH"]
            env = {"HOME": self.home, "PATH": path, "TERM": "xterm", "USER": "me", "LC_ALL": "C.UTF-8"}
            os.execve(SHELL, ["shell"], env)
        self.read()

    def read(self, until=r"\$(\x1b\[0m)? [^\n]*\x1b\[K[^\n]*$", timeout=10):
        """Collect output until it ends with a prompt, or with something else."""
        output = ""
        end = time.time() + timeout
        while time.time() < end:
            if select.select([self.file], [], [], 0.05)[0]:
                try:
                    output += os.read(self.file, 65536).decode(errors="replace")
                except OSError:
                    break
            elif re.search(until, output):
                break
        return output

    def send(self, keys, **options):
        os.write(self.file, keys.encode())
        return self.read(**options)

    def run(self, keys):
        """Press some keys and Enter, and return what the command printed."""
        os.write(self.file, (keys + "\r").encode())
        output = self.read(until=r"\r\n(.|\n)*\$(\x1b\[0m)? \x1b\[K[^\n]*$")
        lines = output.split("\r\n")
        return "\n".join(lines[1:-1])

    def close(self):
        """Press Ctrl+D, and return the exit status."""
        os.write(self.file, b"\x04")
        self.read(until=r"\r\n$", timeout=1)
        return os.waitstatus_to_exitcode(os.waitpid(self.pid, 0)[1])


def check(name, actual, expected):
    global failures
    if actual == expected:
        print("ok  ", name)
    else:
        print("FAIL", name)
        print("     expected", repr(expected))
        print("     got     ", repr(actual))
        failures += 1


def check_in(name, text, expected):
    check(name, expected if expected in text else text, expected)


t = Terminal()
check("typing", t.run("echo hi"), "hi")
check("left and insert", t.run("echo ac" + LEFT + "b"), "abc")
check("home and delete", t.run("xecho hi" + HOME + DELETE), "hi")
check("back by a word", t.run("echo one three" + WORD_LEFT + "two "), "one two three")
check("Ctrl+W, Ctrl+A, Ctrl+K and Ctrl+U", t.run("junk\x01\x0bjunk\x15echo a b\x17c"), "a c")
check("backspace over other alphabets", t.run("echo שלום\x7f\x7f é\x7fe"), "של e")
check("history", t.run(UP + UP + LEFT + LEFT + LEFT + "X"), "Xa c")
check("the new line survives a look at history", t.run("echo draft" + UP + "\033[B"), "draft")
check("a long line", t.run("echo " + "x" * 200 + LEFT * 200 + "y"), "y" + "x" * 200)
check("search", t.run("\x12hi"), "hi")
check("search further back", t.run("\x12echo\x12\x12" + "\x07echo cancelled"), "cancelled")

t.send("half typed")
check_in("Ctrl+C clears the line", t.send("\x03"), "^C")
check("and sets the status", t.run("echo $?"), "130")
os.write(t.file, b"cat\r")
time.sleep(0.3)
t.send("\x03")
check("Ctrl+C stops a program", t.run("echo $?"), "130")
os.write(t.file, b"while true; do true; done\r")
time.sleep(0.3)
t.send("\x03")
check("Ctrl+C stops a loop", t.run("echo $?"), "130")
os.write(t.file, b"while true; do sleep 5; done\r")
time.sleep(0.3)
t.send("\x03")
check("Ctrl+C stops a loop of programs", t.run("echo $?"), "130")
t.send("if true; then\r", until="> ")
check("a command over two lines", t.run("echo inside; fi"), "inside")

os.write(t.file, b"sleep 30\r")
time.sleep(0.3)
check_in("Ctrl+Z stops a program", t.send("\x1a"), "[1] Stopped  sleep")
check_in("bg", t.run("bg"), "[1] Running  sleep")
check_in("jobs", t.run("jobs"), "[1] Running  sleep")
os.write(t.file, b"fg\r")
time.sleep(0.3)
t.send("\x03")
check("fg, then Ctrl+C", t.run("echo $?; jobs"), "130")
os.write(t.file, b"cat | cat\r")
time.sleep(0.3)
t.send("\x1a")
os.write(t.file, b"fg\r")
time.sleep(0.3)
os.write(t.file, b"through both\r")
time.sleep(0.3)
check_in("a stopped pipeline goes on", t.send("\x04"), "through both\r\nthrough both")
check_in("a background job", t.run("sleep 0.1 &"), "[1] ")
time.sleep(0.3)
check_in("reports when it's done", t.run("true"), "[1] Done     sleep 0.1")
t.run("sleep 30 &")
t.run("kill %1")
check_in("kill", t.run("sleep 0.1"), "[1] Done     sleep 30")

os.makedirs(t.home + "/my files/deep")
open(t.home + "/my files/one.txt", "w").close()
open(t.home + "/my files/only.txt", "w").close()
check("complete a directory with a space", t.run("echo my\t"), "my files/")
check("complete a file in the home directory", t.run("echo ~/my\\ files/one\t"), t.home + "/my files/one.txt")
check("complete what matches share", t.run("echo my\\ files/o\tX"), "my files/onX")
check_in("list the matches", t.send("echo my\\ files/on\t"), "one.txt")
t.send("\x03")
check("complete a command", t.run("unse\tNAME; echo $?"), "0")
os.makedirs(t.home + "/repo/.git")
with open(t.home + "/repo/.git/HEAD", "w") as head:
    head.write("ref: refs/heads/feature/x\n")
os.write(t.file, b"cd repo\r")
prompt = re.sub(r"\x1b\[[0-9;]*[mKC]", "", t.read(until=r"feature.*K"))
check_in("the prompt", prompt, "me:~/repo (feature/x)$ ")
t.run("true")
check("Ctrl+D", t.close(), 0)

with open(t.home + "/.shellrc", "w") as startup:
    startup.write("#@alias alias hello='echo hello from'\nWHO=startup\n".replace("#@alias ", ""))
check("the history file is private", os.stat(t.home + "/.shell_history").st_mode & 0o777, 0o600)
t = Terminal(t.home)
check("the startup file", t.run("hello $WHO"), "hello from startup")
t.run(" echo secret")
check("history from last time", t.run("\x12unset"), "0")
check("a space keeps a line out of history", "secret" in t.run("history"), False)
t.run("history -c")
check("history -c also clears the file", os.path.getsize(t.home + "/.shell_history"), 0)
t.close()

shutil.rmtree(t.home)
print(f"{failures} failed" if failures else "All tests passed")
sys.exit(failures > 0)
