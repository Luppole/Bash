# Bash Shell in C

[![Tests](https://github.com/Luppole/Bash/actions/workflows/tests.yml/badge.svg)](https://github.com/Luppole/Bash/actions/workflows/tests.yml)

A small Unix shell written from scratch in C. It runs programs, connects them with pipes, redirects files, expands variables and wildcards, and has its own built-in commands.

![A session in the shell, using pipes, wildcards, redirection and variables](docs/demo.png)

## Build and run

Works on Linux and needs a C compiler and `make`.

```bash
git clone https://github.com/Luppole/Bash.git
cd Bash
make
./shell
```

## Commands

| Command | What it does |
| :-- | :-- |
| `cd [DIR]` | Change directory, or go home |
| `pwd` | Print the current directory |
| `ls [PATH...]` | List files |
| `mkdir DIR...` | Create directories |
| `touch FILE...` | Create empty files |
| `rm [-rf] PATH...` | Delete files, or directories with `-r`. `-f` ignores missing files |
| `cat [FILE...]` | Print files, or whatever is piped in |
| `echo [-n] TEXT` | Print text, without a new line with `-n` |
| `export NAME=VALUE...` | Set variables |
| `unset NAME...` | Remove variables |
| `file [size\|owner\|group\|permissions] PATH` | Show a file's type, or one detail about it |
| `history` | List the commands you've entered |
| `exit [STATUS]` | Quit |

Anything else runs as a program, from your `PATH` or by path, such as `./script`. So do `ls`, `cat`, `mkdir`, `touch` and `file` when you give them options, such as `ls -l`.

## Syntax

| Syntax | What it does |
| :-- | :-- |
| `a \| b` | Send the output of `a` to `b` |
| `a > file`, `a >> file` | Write output to a file, or add to its end |
| `a < file` | Read input from a file |
| `a 2> file`, `a 2>&1` | Redirect errors to a file, or to the output |
| `a && b`, `a \|\| b`, `a ; b` | Run `b` if `a` worked, if it failed, or either way |
| `$NAME`, `${NAME}`, `$?` | A variable, or the status of the last command |
| `*`, `?`, `[abc]` | Match file names |
| `~` | Your home directory |
| `'...'`, `"..."`, `\` | Keep spaces and special characters. Variables still work in double quotes |
| `# ...` | A comment |

Pipes can connect up to 32 commands, mixing built-ins and programs:

```bash
cat words.txt | grep "two words" | wc -l > count.txt && echo "Saved in $PWD"
```

## How it works

- The whole line is checked first, so a syntax error at its end doesn't leave it half done.
- Each pipeline is then expanded just before it runs, so `cd files; echo *` lists the right directory.
- `cd`, `exit`, `export` and `unset` run inside the shell, because they have to change the shell itself.
- For everything else, the shell forks one process per command, connects them with `pipe` and `dup2`, and starts programs with `execvp`.
- Commands in a pipe run at the same time, so large outputs stream through.
- `rm -r` doesn't follow symbolic links, and refuses to delete `/`, the current directory or its parents.
- Ctrl+C stops the running program, not the shell.

It doesn't support background jobs (`&`), shell scripting such as `if` and `for`, or command substitution (`$(...)`). Unlike in Bash, a variable's value is always a single argument, even without quotes.

## Tests

```bash
make test
```
