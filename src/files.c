/* Built-in commands that work with files. */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <limits.h>
#include <pwd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "builtins.h"
#include "util.h"

/* Skip hidden files, like ls does. */
static int is_visible(const struct dirent *entry) { return entry->d_name[0] != '.'; }

static int list_directory(const char *path) {
    struct dirent **entries;
    int count = scandir(path, &entries, is_visible, alphasort);
    if (count < 0) {
        return fail("ls", path);
    }
    for (int i = 0; i < count; i++) {
        printf("%s\n", entries[i]->d_name);
        free(entries[i]);
    }
    free(entries);
    return 0;
}

/* Lists files first, then what's in each directory. */
int cmd_ls(int argc, char **argv) {
    if (argc == 1) {
        return list_directory(".");
    }
    int status = 0;
    int printed = 0;
    struct stat info;
    for (int i = 1; i < argc; i++) {
        if (stat(argv[i], &info) != 0 && lstat(argv[i], &info) != 0) {
            status = fail("ls", argv[i]);
        } else if (!S_ISDIR(info.st_mode)) {
            printf("%s\n", argv[i]);
            printed = 1;
        }
    }
    for (int i = 1; i < argc; i++) {
        if (stat(argv[i], &info) == 0 && S_ISDIR(info.st_mode)) {
            if (argc > 2) {
                printf("%s%s:\n", printed ? "\n" : "", argv[i]);
            }
            status |= list_directory(argv[i]);
            printed = 1;
        }
    }
    return status;
}

int cmd_mkdir(int argc, char **argv) {
    if (argc < 2) {
        return usage("mkdir DIRECTORY...");
    }
    int status = 0;
    for (int i = 1; i < argc; i++) {
        if (mkdir(argv[i], 0777) != 0) {
            status = fail("mkdir", argv[i]);
        }
    }
    return status;
}

int cmd_touch(int argc, char **argv) {
    if (argc < 2) {
        return usage("touch FILE...");
    }
    int status = 0;
    for (int i = 1; i < argc; i++) {
        /* Update the time of a file that exists, or else create it. */
        if (utimensat(AT_FDCWD, argv[i], NULL, 0) == 0) {
            continue;
        }
        int file = errno == ENOENT ? open(argv[i], O_WRONLY | O_CREAT, 0666) : -1;
        if (file < 0) {
            status = fail("touch", argv[i]);
        } else {
            close(file);
        }
    }
    return status;
}

/* Delete a directory and everything in it, without following links. */
static int remove_tree(const char *path) {
    DIR *dir = opendir(path);
    if (dir == NULL) {
        return fail("rm", path);
    }

    int status = 0;
    struct dirent *entry;
    while ((entry = readdir(dir)) != NULL) {
        if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0) {
            continue;
        }
        char *child;
        if (asprintf(&child, "%s/%s", path, entry->d_name) < 0) {
            status = 1;
            break;
        }
        struct stat info;
        if (lstat(child, &info) != 0) {
            status = fail("rm", child);
        } else if (S_ISDIR(info.st_mode)) {
            status |= remove_tree(child);
        } else if (unlink(child) != 0) {
            status = fail("rm", child);
        }
        free(child);
    }
    closedir(dir);

    return rmdir(path) == 0 ? status : fail("rm", path);
}

/* The root, the current directory and its parents are never deleted. */
static int is_protected(const char *path) {
    char target[PATH_MAX];
    char current[PATH_MAX];
    if (realpath(path, target) == NULL || getcwd(current, sizeof(current)) == NULL) {
        return 1;
    }
    size_t length = strlen(target);
    return strcmp(target, "/") == 0 || (strncmp(current, target, length) == 0 &&
                                        (current[length] == '/' || current[length] == '\0'));
}

int cmd_rm(int argc, char **argv) {
    int recursive = 0;
    int force = 0; /* missing files aren't an error */
    int first = 1;
    for (; first < argc && argv[first][0] == '-' && argv[first][1] != '\0'; first++) {
        if (strcmp(argv[first], "--") == 0) {
            first++;
            break;
        }
        for (const char *option = argv[first] + 1; *option != '\0'; option++) {
            if (*option == 'r' || *option == 'R') {
                recursive = 1;
            } else if (*option == 'f') {
                force = 1;
            } else {
                return usage("rm [-rf] PATH...");
            }
        }
    }
    if (argc <= first) {
        return force ? 0 : usage("rm [-rf] PATH...");
    }

    int status = 0;
    for (int i = first; i < argc; i++) {
        struct stat info;
        if (lstat(argv[i], &info) != 0) {
            if (!force || errno != ENOENT) {
                status = fail("rm", argv[i]);
            }
        } else if (!S_ISDIR(info.st_mode)) {
            if (unlink(argv[i]) != 0) {
                status = fail("rm", argv[i]);
            }
        } else if (!recursive) {
            fprintf(stderr, "rm: %s: is a directory (use rm -r)\n", argv[i]);
            status = 1;
        } else if (is_protected(argv[i])) {
            fprintf(stderr, "rm: %s: refusing to delete this directory\n", argv[i]);
            status = 1;
        } else {
            status |= remove_tree(argv[i]);
        }
    }
    return status;
}

/* Print what there is right away, rather than waiting for more. */
static int copy_to_stdout(int file) {
    char buffer[65536];
    ssize_t size;
    fflush(stdout);
    while ((size = read(file, buffer, sizeof(buffer))) != 0) {
        if (size < 0) {
            return -1;
        }
        for (ssize_t done = 0; done < size;) {
            ssize_t written = write(STDOUT_FILENO, buffer + done, (size_t)(size - done));
            if (written < 0) {
                return -1;
            }
            done += written;
        }
    }
    return 0;
}

int cmd_cat(int argc, char **argv) {
    if (argc == 1) {
        return copy_to_stdout(STDIN_FILENO) == 0 ? 0 : fail("cat", "input");
    }
    int status = 0;
    for (int i = 1; i < argc; i++) {
        int file = open(argv[i], O_RDONLY | O_CLOEXEC);
        if (file < 0) {
            status = fail("cat", argv[i]);
            continue;
        }
        if (copy_to_stdout(file) != 0) {
            status = fail("cat", argv[i]);
        }
        close(file);
    }
    return status;
}

static const char *type_name(mode_t mode) {
    if (S_ISREG(mode)) {
        return mode & S_IXUSR ? "executable file" : "regular file";
    }
    if (S_ISDIR(mode))
        return "directory";
    if (S_ISLNK(mode))
        return "symbolic link";
    if (S_ISCHR(mode))
        return "character device";
    if (S_ISBLK(mode))
        return "block device";
    if (S_ISFIFO(mode))
        return "FIFO";
    if (S_ISSOCK(mode))
        return "socket";
    return "unknown file type";
}

static void print_permissions(mode_t mode) {
    const char letters[] = "rwxrwxrwx";
    for (int i = 0; i < 9; i++) {
        putchar(mode & (0400 >> i) ? letters[i] : '-');
    }
    putchar('\n');
}

int cmd_file(int argc, char **argv) {
    if (argc != 2 && argc != 3) {
        return usage("file [size|owner|group|permissions] PATH");
    }
    const char *field = argc == 3 ? argv[1] : "type";
    const char *path = argv[argc - 1];

    struct stat info;
    if (lstat(path, &info) != 0) {
        return fail("file", path);
    }
    if (strcmp(field, "type") == 0) {
        printf("%s\n", type_name(info.st_mode));
    } else if (strcmp(field, "size") == 0) {
        printf("%lldB\n", (long long)info.st_size);
    } else if (strcmp(field, "owner") == 0) {
        struct passwd *owner = getpwuid(info.st_uid);
        printf("%s\n", owner != NULL ? owner->pw_name : "unknown");
    } else if (strcmp(field, "group") == 0) {
        struct group *group = getgrgid(info.st_gid);
        printf("%s\n", group != NULL ? group->gr_name : "unknown");
    } else if (strcmp(field, "permissions") == 0) {
        print_permissions(info.st_mode);
    } else {
        return usage("file [size|owner|group|permissions] PATH");
    }
    return 0;
}
