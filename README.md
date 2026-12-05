# FAT32 File System Utility

A C implementation of a shell-like utility for mounting and manipulating a FAT32 file system 
image. The program reads the FAT32 boot sector and FAT/directory structures, maintains the 
current directory and open-file state, and supports navigating and modifying the image.

## Group Members
- **John Simson**: jrs22bf@fsu.edu
- **Riley Galpin**: rg22bf@fsu.edu
- **Taylor Vaughn**: tmv22a@fsu.edu

## Division of Labor (after)

### Part 1: Mounting the Image
- **Responsibilities**: Mount FAT32 image files, parse file system metadata, maintain the shell prompt and image state, and safely unmount on exit.
- **Assigned to**: Riley Galpin

### Part 2: Navigation
- **Responsibilities**: Implement `cd` and `ls`.
- **Assigned to**: Riley Galpin

### Part 3: Create
- **Responsibilities**: Implement `mkdir` and `creat`.
- **Assigned to**: Taylor Vaughn

### Part 4: Read
- **Responsibilities**: Implement `open`, `close`, `lsof`, `lseek`, and `read`.
- **Assigned to**: Taylor Vaughn

### Part 5: Update
- **Responsibilities**: Implement `write` and `mv`.
- **Assigned to**: John Simson

### Part 6: Delete
- **Responsibilities**: Implement `rm` and `rmdir`. Final Testing. Readme Polish.
- **Assigned to**: John Simson


## File Listing

```text
COP4610Proj3/
├── Makefile
├── README.md
├── fat32.img
├── fat32.img.tar.gz
├── bin/   
│   └── filesys -ignored
├── include/
│   ├── commands.h
│   ├── directory.h
│   ├── fat32.h
│   ├── lexer.h
│   └── open_files.h
├── obj/   
│   ├── *.o   -ignored
│   └── *.d   -ignored
└── src/
    ├── cmd_create.c
    ├── cmd_delete.c
    ├── cmd_mount.c
    ├── cmd_navigate.c
    ├── cmd_read.c
    ├── cmd_update.c
    ├── commands.c
    ├── directory.c
    ├── fat32.c
    ├── lexer.c
    ├── main.c
    └── open_files.c
```

## How to Compile and Execute

### Requirements
- Linux environment
- GCC
- `make`
- A FAT32 image file

### Compilation

From `COP4610Proj3/`:

```bash
make
```

This compiles the C sources in `src/` and creates the executable at `bin/filesys`.

To remove compiled objects and the executable:

```bash
make clean
```

### Execution

Run with the included image:

```bash
make run
```

The Makefile defaults `IMG` to `fat32.img`. Alternatively, run the executable directly:

```bash
./bin/filesys fat32.img
```

Specify another image with `make run`:

```bash
make run IMG=/path/to/image.img
```

or:

```bash
./bin/filesys /path/to/image.img
```

The shell prints the image name and current directory in its prompt. Run `exit` or press Ctrl-D to close the program. Commands include:

```text
info
exit
cd [DIRNAME]
ls
mkdir [DIRNAME]
creat [FILENAME]
open [FILENAME] [-r|-w|-rw|-wr]
close [FILENAME]
lsof
lseek [FILENAME] [OFFSET]
read [FILENAME] [SIZE]
write [FILENAME] ["STRING"]
mv [FILENAME/DIRNAME] [NEW_FILENAME/DIRECTORY]
rm [FILENAME]
rmdir [DIRNAME]
```

## Bugs
- No confirmed bugs at the time of this README update.

## Considerations
- FAT32 long directory entries are skipped.
- File and directory names are expected to fit the short 8.3 name assumptions in the assignment.
- The utility stores open-file information in memory and supports up to 10 open files.
