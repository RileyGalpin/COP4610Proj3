
#ifndef OPEN_FILES_H
#define OPEN_FILES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "fat32.h"

#define MAX_OPEN_FILES 10
#define OPEN_FILE_NAME_LEN 13
#define OPEN_FILE_PATH_LEN (MAX_PATH_LEN + OPEN_FILE_NAME_LEN + 1)

typedef struct {
    bool in_use;
    char name[OPEN_FILE_NAME_LEN];
    char mode[4];
    char path[OPEN_FILE_PATH_LEN];

    uint32_t first_cluster;
    uint32_t file_size;
    uint64_t offset;
} OpenFile;

/* Open-file table management. */
void open_files_init(void);
OpenFile *open_file_find(const char *path);
int open_file_add(const OpenFile *file);
void open_file_remove(const char *path);
OpenFile *open_file_at(size_t index);

#endif
