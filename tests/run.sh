#!/bin/sh
# Feeds commands to the shell and compares its output. Usage: tests/run.sh ./shell
shell=$(realpath "$1")
examples=$(realpath "$(dirname "$0")/../examples")
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cd "$work" || exit 1
failures=0

export HOME="$work" # so that nothing of yours is read or changed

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

check "commands don't swallow later lines" 'echo hi | cat
echo next' 'hi
next'
check "programs read the lines after them" 'sh -c "read line; echo \$line"
from input
echo next' 'from input
next'
check "backslashes in double quotes" 'printf "a\nb \"q\" \$HOME\n"' 'a
b "q" $HOME'
check "options go to the program" 'mkdir -p deep/er
ls -d deep/er' 'deep/er'
check "rm -rf" 'rm -rf deep missing
ls deep' 'ls: deep: No such file or directory' 1
check "rm -rf won't delete a parent" "mkdir -p up/down
cd up/down
rm -rf $work/up" "rm: $work/up: refusing to delete this directory" 1
touch -d 2001-01-01 old
check "touch updates the time" 'touch old
find old -newermt 2002-01-01' 'old'

mkdir files && touch files/b.txt files/a.txt files/c.md files/.hidden
check "wildcards" 'echo files/*.txt files/?.md files/[ab].txt' \
    'files/a.txt files/b.txt files/c.md files/a.txt files/b.txt'
check "quoted wildcards and no match" 'echo "files/*" files/\* files/*.zip' 'files/* files/* files/*.zip'
check "ls with many files" 'ls files/*.txt' 'files/a.txt
files/b.txt'
check "ls with files and directories" 'ls files script' 'script

files:
a.txt
b.txt
c.md'

check "variables" 'export NAME="two  words"
echo $NAME ${NAME}s "$NAME" '"'"'$NAME'"'"' $ [$NOT_SET]
sh -c "echo \$NAME"
unset NAME
echo [$NAME]' 'two words two wordss two  words $NAME $ []
two words
[]'
check "variables split outside quotes" 'F="a  files/*.md"
printf "[%s]" $F "$F" $NOT_SET "$NOT_SET"' '[a][files/c.md][a  files/*.md][]'
check "shell variables aren't exported" 'A=1; B=2; export B
sh -c "echo [\$A] [\$B]"' '[] [2]'
check "a variable for one command" 'A=old
A=new sh -c "echo \$A"
echo $A' 'new
old'
check "defaults and lengths" 'A=four; echo ${#A} ${B:-"de fault"} ${A:-no}' '4 de fault four'
check "a bad variable" 'echo ${A!}' 'shell: bad variable: expected ${NAME}' 1
check "last status" 'false
echo $?; echo $?' '1
0'
check "home directory" 'echo ~ ~/x a~ "~"' "$HOME $HOME/x a~ ~"

check "redirect output and input" 'echo one > out
echo two >> out
cat < out
wc -l < out' 'one
two
2'
check "redirect errors" 'cat nope 2> err; cat err
cat nope > both 2>&1; cat both' 'cat: nope: No such file or directory
cat: nope: No such file or directory'
check "redirect a built-in and restore" 'cd nope 2> err
echo visible
cat err' 'visible
cd: nope: No such file or directory'
check "redirect in a pipe" 'echo b > in; echo a >> in; cat < in | sort > out; cat out' 'a
b'
check "redirect to a bad path" 'echo x > no/file' 'shell: no/file: No such file or directory' 1
check "a number before > is an argument" 'echo 12 > out; cat out' '12'

check "and, or, then" 'true && echo yes || echo no; false && echo yes || echo no; echo end' 'yes
no
end'
check "no spaces" 'true&&echo a;echo b||echo c' 'a
b'
check "expansion happens as commands run" 'cd files; echo *' 'a.txt b.txt c.md'
check "exit stops the line" 'exit 4; echo unreachable' '' 4
check "a syntax error runs nothing" 'echo first; echo second &&' "syntax error: nothing after '&&'" 2
check "operators need commands" 'echo a ;; echo b' "syntax error near ';'" 2
check "redirect needs a file" 'echo a >' 'syntax error: expected a file name after a redirection' 2
check "not" '! false && echo yes; ! true || echo no' 'yes
no'
check "a command over several lines" 'echo one \
  two &&
echo "three
four"' 'one two
three
four'
check "cd to the previous directory" 'cd files; cd ..; cd -' "$work/files"
check "type" 'type cd; type nope' 'cd is built into the shell
type: nope: not found' 1
check "comments" '# nothing
echo a#b # c' 'a#b'

check "if" 'if false; then echo a; elif true; then echo b; else echo c; fi
if false; then echo a
else echo c; fi
if false; then echo a; fi; echo $?' 'b
c
0'
check "for" 'for f in files/*.txt "x  y"; do echo "<$f>"; done' '<files/a.txt>
<files/b.txt>
<x  y>'
check "while, until and break" 'N=
while true; do N=x$N; if [ $N = xxx ]; then break; fi; echo $N; done
until [ $N = x ]; do N=x; done; echo $N' 'x
xx
x'
check "continue and nested loops" 'for a in 1 2 3; do for b in x y; do
if [ $a = 2 ]; then continue 2; fi
if [ $b = y ]; then break; fi
echo $a$b; done; done' '1x
3x'
check "a loop in a pipe and a file" 'for i in b a; do echo $i; done | sort > out; cat out
if true; then echo hi; fi > out; cat out' 'a
b
hi'
check "keywords as arguments" 'echo if then done' 'if then done'
check "an unfinished if" 'if true; then echo a' "syntax error: missing 'fi'" 2
check "a misplaced word" 'echo a; done' "syntax error near 'done'" 2
check "break outside a loop" 'break' 'break: not in a loop' 1

check "functions" 'greet() { echo "hi $1, $# of: $*"; }
greet "a b" c
greet' 'hi a b, 2 of: a b c
hi , 0 of: '
check "return and recursion" 'f() { if [ $# = 0 ]; then return 7; fi; echo $1; shift; f "$@"; echo never mind; return 3; }
f "a b" c | head -n 2
g() { return 7; echo unreachable; }
g; echo $?' 'a b
c
7'
check "quoted arguments stay separate" 'f() { printf "[%s]" "$@" end; }
f "a b" "" c; f' '[a b][][c][end][end]'
check "for without a list" 'f() { for x; do echo "$x"; done; }
f "a b" c' 'a b
c'
check "groups and subshells" '{ echo a; echo b; } | wc -l
A=1; (A=2; cd files; exit 3); echo $? $A
pwd' "2
3 1
$work"
check "endless recursion" 'f() { f; }
f' 'f: too many nested calls' 1
check "a function that replaces itself" 'f() { f() { echo new; }; echo old; }
f; f' 'old
new'

# run NAME EXPECTED_OUTPUT EXPECTED_STATUS ARGUMENT...
run() {
    name=$1 expected=$2 expected_status=$3
    shift 3
    output=$("$shell" "$@" 2>&1)
    status=$?
    if [ "$output" = "$expected" ] && [ "$status" = "$expected_status" ]; then
        echo "ok   $name"
    else
        echo "FAIL $name (status $status)"
        echo "$output" | sed 's/^/     /'
        failures=$((failures + 1))
    fi
}

cat > script.shell <<'END'
echo "$0 got $#: $2"
while read first rest; do echo "$rest, $first"; done < names
exit 5
echo unreachable
END
printf 'Ada  Lovelace\nAlan Mathison Turing\n' > names
run "a script file" 'script.shell got 2: b c
Lovelace, Ada
Mathison Turing, Alan' 5 script.shell a 'b c'
run "commands as an argument" 'name x' 0 -c 'echo $0 $1' name x
run "a missing script" 'shell: nope: No such file or directory' 127 nope
run "version" 'shell 2.0.0' 0 --version
run "an unknown option" 'shell: -x: unknown option, or something is missing after it' 2 -x
echo 'A=sourced; return; A=no' > library
check "source" 'source library; echo $A' 'sourced'

check "command substitution" 'echo "[$(echo a; echo "b  c")]" $(echo "b  c") x$(echo y)z
for f in $(ls files); do echo $f; done | wc -l
echo "$(echo "$(echo "nested )")")"' '[a
b  c] b c xyz
3
nested )'
check "status of a substitution" 'A=$(exit 4); echo $?; A=b; echo $?; false; echo $(true) $?' '4
0
1'

check "arithmetic" 'N=5; echo $((N * 2 + 1)) $((2 + 3 * 4 - 10 / 3)) $(((2 + 3) * 4)) $((7 % 4 << 2)) $(($N > 4 && !0)) $((-N - -3)) $((0x10))' '11 11 20 12 1 -2 16'
check "counting" 'I=0; while [ $I -lt 3 ]; do I=$((I + 1)); echo $I; done' '1
2
3'
check "arithmetic at the limits" 'M=$((1 << 63)); echo $((M / -1)) $((M % -1)) $((M - 1))' '-9223372036854775808 0 9223372036854775807'
check "division by zero" 'echo $((1 / 0)); echo next' 'shell: 1 / 0: division by zero
next'
check "broken arithmetic" 'echo $((1 +))' 'shell: 1 +: expected a number' 1

check "background jobs and wait" '(sleep 0.2; echo late) &
echo early
wait
echo done' 'early
late
done'
check "status of a background job" 'sh -c "exit 6" &
wait $!; echo $?
wait 1; echo $?' '6
wait: 1: no such job
127'
check "kill a job" 'sleep 30 &
kill -TERM %1; wait $!; echo $?' '143'
check "a chain in the background" 'false && echo no || echo yes &
wait' 'yes'

check "aliases" 'alias say="echo said" say2="say twice;" ls="ls files"
say a; say2 say b
ls | head -n 1
unalias say
say' 'said a
said twice
said b
a.txt
say: command not found' 127
check "an alias of itself" 'alias a="b x" b="a y; b"
a' 'a: command not found
b: command not found' 127

run "the fizzbuzz example" '1
2
Fizz
4
Buzz' 0 "$examples/fizzbuzz.shell" 5
run "the line counting example" '3 names.txt
4 more.txt
7 in total' 0 -c 'seq 3 > names.txt; seq 4 > more.txt; cd .; source "$0"' "$examples/count-lines.shell" names.txt more.txt
run "the guessing example" '2' 0 -c 'for I in 0 x; do echo $I; done | "$1" "$0" | grep -c -e Higher -e "number\.$"' "$examples/guess.shell" "$shell"

# Large output has to stream through the pipe without blocking.
seq 1 200000 > big
check "large pipe" 'cat big | tail -n 1' '200000'

[ "$failures" -eq 0 ] && echo "All tests passed" || echo "$failures failed"
[ "$failures" -eq 0 ]
