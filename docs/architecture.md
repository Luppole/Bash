# How the shell works

A line goes through three steps: it's parsed into a tree, the words of each command are expanded, and the command runs.

```mermaid
flowchart LR
    main["main.c<br>reads lines"] --> parser["parser.c<br>builds a tree"]
    parser --> execute["execute.c<br>walks the tree"]
    execute --> expand["expand.c<br>turns words into arguments"]
    execute --> builtins["builtins.c, files.c<br>built-in commands"]
    execute --> jobs["jobs.c<br>processes and the terminal"]
    editor["editor.c, complete.c<br>typing"] --> main
```

## Reading

`run_stream` in `main.c` reads one line at a time and parses what it has so far. If the parser says that the text is incomplete, as in `if true; then`, it reads another line and tries again. The same function runs the terminal, scripts, `source`, `-c` and `$(...)`.

Input is read without a buffer. Programs share the shell's input, so a buffer would take lines that are meant for them.

In a terminal, `editor.c` reads the keys. It turns off the terminal's own line editing while you type, and turns it back on before a command runs.

## Parsing

`parser.c` is a recursive descent parser: one function for each part of the language. A list holds chains, a chain holds pipelines joined by `&&` and `||`, and a pipeline holds commands.

Words stay as they were typed, with their quotes and `$`. Their values can change before the command runs, as in `cd files; echo *`, so it's too early to replace them.

## Expanding

`expand.c` goes over each word once and builds two versions of it: the text, and a pattern for `glob` in which quoted wildcards are escaped. That's how `"*"` stays a star while `*` matches files. Spaces in an unquoted variable end the current argument and start another.

`$((...))` is handled by `arithmetic.c`, which reads operators by priority.

## Running

`execute.c` walks the tree. Built-ins that change the shell, such as `cd`, run inside it, and so do functions and loops. Anything else gets its own process. A pipeline starts all of its commands at once and connects them with pipes.

`break`, `return`, `exit` and Ctrl+C each set a flag. Every list and loop checks the flags after each command, and stops early if one is set.

## Jobs

In a terminal, `jobs.c` puts each pipeline in its own process group and hands it the terminal. Ctrl+C and Ctrl+Z then reach that group and not the shell. When the job ends or stops, the shell takes the terminal back and restores its settings.

In scripts, everything stays in one group, so Ctrl+C stops the whole script.

## Tests

- `tests/run.sh` feeds commands to the shell and compares the output.
- `tests/terminal.py` opens a real terminal and presses keys, for editing, completion and job control.

GitHub runs both with GCC and Clang, and again with checks for memory errors and undefined behaviour.
