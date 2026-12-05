
#include "open_files.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>

/* The table holds information about up to 10 open files. */
static OpenFile open_files[MAX_OPEN_FILES];

/* FAT paths are case-insensitive, so compare paths one character at a time. */
static bool paths_equal(const char *left, const char *right)
{
    while (*left != '\0' && *right != '\0') {
        if (toupper((unsigned char)*left) != toupper((unsigned char)*right))
            return false;
        left++;
        right++;
    }
    return *left == *right;
}

/* Initialize all table entries as unused. */
void open_files_init(void)
{
    memset(open_files, 0, sizeof(open_files));
}

/* Find an open file by its full path. */
OpenFile *open_file_find(const char *path)
{
    size_t i;

    for (i = 0; i < MAX_OPEN_FILES; i++) {
        if (open_files[i].in_use &&
            paths_equal(open_files[i].path, path)) {
            return &open_files[i];
        }
    }

    return NULL;
}

/* Add a file to the first available table slot. */
int open_file_add(const OpenFile *file)
{
    size_t i;

    for (i = 0; i < MAX_OPEN_FILES; i++) {
        if (!open_files[i].in_use) {
            open_files[i] = *file;
            open_files[i].in_use = true;
            return (int)i;
        }
    }

    printf("Error: maximum number of open files reached\n");
    return -1;
}

/* Remove a file from the table by its full path. */
void open_file_remove(const char *path)
{
    OpenFile *file = open_file_find(path);

    if (file != NULL)
        memset(file, 0, sizeof(*file));
}

/* Return the table entry at a given index, or NULL if unused. */
OpenFile *open_file_at(size_t index)
{
    if (index >= MAX_OPEN_FILES || !open_files[index].in_use)
        return NULL;

    return &open_files[index];
}
