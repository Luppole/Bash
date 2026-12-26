#!/bin/sh
# Feeds commands to the shell and compares its output. Usage: tests/run.sh ./shell
shell=$(realpath "$1")
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cd "$work" || exit 1
failures=0

# check NAME INPUT EXPECTED_OUTPUT [EXPECTED_STATUS]
check() {
    output=$(printf '%s\n' "$2" | "$shell" 2>&1)
    status=$?
    if [ "$output" = "$3" ] && [ "$status" = "${4:-0}" ]; then
        echo "ok   $1"
    else
        echo "FAIL $1 (status $status)"
        echo "$output" | sed 's/^/     /'
        failures=$((failures + 1))
    fi
}

check "echo" 'echo hello   world' 'hello world'
check "quotes" "echo \"a  b\" 'c | d' e\\ f" 'a  b c | d e f'
check "empty argument" 'printf "[%s]" "" x' '[][x]'
check "echo keeps command names" 'echo cat rm file' 'cat rm file'
check "cd and pwd" 'mkdir sub
cd sub
pwd' "$work/sub"
check "cd goes home" "cd
pwd" "$HOME"
check "touch and ls are sorted" 'cd sub
touch b a
ls' 'a
b'
check "history" 'pwd
history' "$work
1: pwd
2: history"
printf 'one\ntwo\nthree\n' > words
check "cat" 'cat words' 'one
two
three'
check "pipe to a program" 'cat words | grep t' 'two
three'
check "three commands" 'cat words|grep t|wc -l' '2'
check "pipe to a built-in" 'echo hi | cat' 'hi'
check "file type" 'file words
file sub' 'regular file
directory'
check "file size" 'file size words' '14B'
chmod 640 words
check "file permissions" 'file permissions words' 'rw-r-----'
printf '#!/bin/sh\necho "ran $1"\n' > script && chmod +x script
check "runs a local program" './script now' 'ran now'
check "rm" 'rm words
cat words' 'cat: words: No such file or directory' 1
check "rm needs -r for directories" 'rm sub' 'rm: sub: is a directory (use rm -r)' 1
check "rm won't delete the current directory" 'rm -r .' 'rm: .: refusing to delete this directory' 1
mkdir outside && touch outside/keep && ln -s ../outside sub/link
check "rm -r doesn't follow links" 'rm -r sub
ls outside' 'keep'
check "unknown commands don't quit" 'nope
echo still here' 'nope: command not found
still here'
check "status of a missing command" 'nope' 'nope: command not found' 127
check "exit status" 'exit 3
echo unreachable' '' 3
check "syntax errors" 'echo a |' "syntax error: nothing after '|'" 2
check "missing quote" 'echo "a' 'syntax error: missing closing "' 2

# Large output has to stream through the pipe without blocking.
seq 1 200000 > big
check "large pipe" 'cat big | tail -n 1' '200000'

[ "$failures" -eq 0 ] && echo "All tests passed" || echo "$failures failed"
[ "$failures" -eq 0 ]
