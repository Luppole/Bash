# Bash Shell in C

A small Unix shell written from scratch in C. It has built-in commands, runs programs, connects them with pipes and keeps a history.

## Build and run

Works on Linux and needs a C compiler and `make`.

```bash
git clone https://github.com/luppole/Bash.git
cd Bash
make
./shell
```

## Commands

| Command | What it does |
| :-- | :-- |
| `cd [DIR]` | Change directory, or go home |
| `pwd` | Print the current directory |
| `ls [DIR]` | List files |
| `mkdir DIR...` | Create directories |
| `touch FILE...` | Create empty files |
| `rm [-r] PATH...` | Delete files, or directories with `-r` |
| `cat [FILE...]` | Print files, or whatever is piped in |
| `echo TEXT` | Print text |
| `file [size\|owner\|group\|permissions] PATH` | Show a file's type, or one detail about it |
| `history` | List the commands you've entered |
| `exit [STATUS]` | Quit |

Anything else runs as a program, from your `PATH` or by path, such as `./script`.

## Pipes and quotes

Connect any number of commands with `|`, mixing built-ins and programs:

```bash
cat words.txt | grep "two words" | wc -l
```

Single quotes, double quotes and backslashes work for arguments with spaces.

## How it works

- Each line is split into commands and arguments, without changing the text inside quotes.
- A single built-in runs inside the shell, because `cd` and `exit` have to change the shell itself.
- For everything else, the shell forks one process per command, connects them with `pipe` and `dup2`, and starts programs with `execvp`.
- Commands in a pipe run at the same time, so large outputs stream through.
- `rm -r` doesn't follow symbolic links, and refuses to delete `/`, the current directory or its parents.

It doesn't support variables, wildcards, redirection (`>`) or background jobs (`&`).

## Tests

```bash
make test
```
