# Bash Shell in C

[![Tests](https://github.com/Luppole/Bash/actions/workflows/tests.yml/badge.svg)](https://github.com/Luppole/Bash/actions/workflows/tests.yml)

A Unix shell written from scratch in C, using only the standard system library. It runs scripts with loops and functions, controls jobs, and has its own line editor with history search and tab completion.

![A session in the shell, with a loop, a function, tab completion and a background job](docs/demo.png)

## Build and run

Works on Linux and needs a C compiler and `make`.

```bash
git clone https://github.com/Luppole/Bash.git
cd Bash
make
./shell
```

`sudo make install` puts it in `/usr/local/bin`. You can also run a script or a single command:

```bash
./shell examples/guess.shell
./shell -c 'for f in *.md; do wc -l $f; done'
```

## Features

- **Scripts:** `if`, `while`, `until`, `for`, functions, groups and subshells
- **Values:** variables, arguments, wildcards, `$(commands)` and `$((arithmetic))`
- **Pipes and files:** any mix of programs and built-ins, with `<`, `>`, `>>`, `2>` and `2>&1`
- **Jobs:** `&`, Ctrl+Z, `jobs`, `fg`, `bg`, `wait` and `kill`
- **Typing:** line editing in any alphabet, Ctrl+R to search the history, and Tab to complete commands and files
- **Yours to set up:** aliases, a startup file, and a prompt that shows the Git branch

## Language

```bash
# Functions, arguments and arithmetic
countdown() {
    N=${1:-3}
    while [ $N -gt 0 ]; do
        echo $N
        N=$((N - 1))
    done
}
countdown 5 | tail -n 2

# Loops over files, and the output of commands
for FILE in src/*.c; do
    if grep -q main "$FILE"; then
        echo "$FILE has $(wc -l < "$FILE") lines"
    fi
done
```

| Syntax | What it does |
| :-- | :-- |
| `a \| b` | Send the output of `a` to `b` |
| `a > file`, `a >> file`, `a < file` | Write, add to or read from a file |
| `a 2> file`, `a 2>&1` | Redirect errors to a file, or to the output |
| `a && b`, `a \|\| b`, `a ; b` | Run `b` if `a` worked, if it failed, or either way |
| `a &`, `! a` | Run in the background, or swap success and failure |
| `{ a; b; }`, `( a; b )` | Group commands, in the shell or in a copy of it |
| `NAME=value`, `NAME=value a` | Set a variable, or set it for one command |
| `$NAME`, `${NAME:-default}`, `${#NAME}` | A variable, one with a default, or its length |
| `$1`, `$#`, `$@`, `$?`, `$$`, `$!` | Arguments, last status, and process ids |
| `$(a)`, `$((1 + 2))` | The output of a command, or a calculation |
| `*`, `?`, `[abc]`, `~` | Match file names, or your home directory |
| `'...'`, `"..."`, `\`, `#` | Quotes, and comments |

It doesn't support `case`, arrays, here-documents (`<<`) or backticks.

## Built-in commands

| Commands | What they do |
| :-- | :-- |
| `cd [DIR\|-]`, `pwd` | Change the directory, or print it |
| `ls`, `cat`, `mkdir`, `touch`, `rm [-rf]` | Work with files |
| `file [size\|owner\|group\|permissions] PATH` | Show a file's type, or one detail about it |
| `echo [-n]`, `read NAME...` | Print text, or read a line |
| `export`, `unset`, `shift` | Change variables and arguments |
| `source FILE`, `type NAME...` | Run a file in this shell, or see what a name runs |
| `alias`, `unalias`, `history [-c]` | Short names, and earlier lines |
| `jobs`, `fg`, `bg`, `wait`, `kill` | Control jobs |
| `break`, `continue`, `return`, `exit` | Leave loops, functions or the shell |
| `true`, `false`, `:` | Do nothing |

`ls`, `cat`, `mkdir`, `touch` and `file` hand over to the system's program when you give them options, such as `ls -l`. `rm -r` doesn't follow symbolic links, and refuses to delete `/`, the current directory or its parents.

## Keys

| Key | What it does |
| :-- | :-- |
| Tab | Complete a command or file, or list the matches |
| Up, Down | Go through the history |
| Ctrl+R | Search the history. Press it again for older matches |
| Ctrl+A, Ctrl+E | Go to the start or end of the line |
| Alt+B, Alt+F | Move by a word |
| Ctrl+W, Ctrl+U, Ctrl+K | Delete a word, or everything before or after the cursor |
| Ctrl+C, Ctrl+Z | Stop or pause the running command |
| Ctrl+L, Ctrl+D | Clear the screen, or quit |

## Your settings

The shell runs `~/.shellrc` when it starts in a terminal:

```bash
alias ll='ls -l' gs='git status'
export EDITOR=nano
```

History is kept in `~/.shell_history`. A line that starts with a space isn't saved.

## Development

[How the shell works](docs/architecture.md) explains the code in `src/`.

```bash
make test     # also needs Python 3
make lint     # needs clang-format, cppcheck and shellcheck
```
