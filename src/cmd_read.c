
#include "commands.h"
#include "directory.h"
#include "open_files.h"
#include <errno.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>

/* Part 4: open a file. */
int cmd_open(Fat32Image *img, tokenlist *args)
{
    const char *filename = args->items[1];
    const char *flags = args->items[2];

    DirEntry entry;
    OpenFile file = {0};
    int rc;

    if (strcmp(flags, "-r") != 0 &&
        strcmp(flags, "-w") != 0 &&
        strcmp(flags, "-rw") != 0 &&
        strcmp(flags, "-wr") != 0) {
        printf("Error: invalid open mode '%s'\n", flags);
        return CMD_CONTINUE;
    }

    rc = dir_find(img, img->cwd_cluster, filename, &entry, NULL);

    if (rc < 0)
        return CMD_CONTINUE;

    if (rc == 0) {
        printf("Error: file '%s' does not exist\n", filename);
        return CMD_CONTINUE;
    }

    if (dir_entry_is_directory(&entry)) {
        printf("Error: '%s' is a directory\n", filename);
        return CMD_CONTINUE;
    }

    snprintf(file.path, sizeof(file.path), "%s/%s",
             img->cwd_path, filename);

    if (open_file_find(file.path) != NULL) {
        printf("Error: file '%s' is already open\n", filename);
        return CMD_CONTINUE;
    }

    strncpy(file.name, filename, sizeof(file.name) - 1);
    strncpy(file.mode, flags, sizeof(file.mode) - 1);

    file.first_cluster = dir_entry_cluster(&entry);
    file.file_size = entry.DIR_FileSize;
    file.offset = 0;
    file.in_use = true;

    if (open_file_add(&file) < 0)
        return CMD_CONTINUE;

    printf("File '%s' opened successfully\n", filename);
    return CMD_CONTINUE;
}

/* Part 4: close a file. */
int cmd_close(Fat32Image *img, tokenlist *args)
{
    const char *filename = args->items[1];
    char path[OPEN_FILE_PATH_LEN];
    DirEntry entry;
    int rc;

    rc = dir_find(img, img->cwd_cluster, filename, &entry, NULL);

    if (rc < 0)
        return CMD_CONTINUE;

    if (rc == 0) {
        printf("Error: file '%s' does not exist\n", filename);
        return CMD_CONTINUE;
    }

    snprintf(path, sizeof(path), "%s/%s",
             img->cwd_path, filename);

    if (open_file_find(path) == NULL) {
        printf("Error: file '%s' is not open\n", filename);
        return CMD_CONTINUE;
    }

    open_file_remove(path);

    printf("File '%s' closed successfully\n", filename);
    return CMD_CONTINUE;
}

/* Part 4: list all open files. */
int cmd_lsof(Fat32Image *img, tokenlist *args)
{
    size_t i;
    OpenFile *file;
    int found = 0;

    (void)img;
    (void)args;

    printf("Index  Filename       Mode  Offset  Path\n");

    for (i = 0; i < MAX_OPEN_FILES; i++) {
        file = open_file_at(i);

        if (file != NULL) {
            printf("%-6zu %-14s %-5s %-7llu %s\n",
                   i,
                   file->name,
                   file->mode,
                   (unsigned long long)file->offset,
                   file->path);
            found = 1;
        }
    }

    if (!found)
        printf("No files are currently open\n");

    return CMD_CONTINUE;
}


/* Part 4: change the current file offset. */
int cmd_lseek(Fat32Image *img, tokenlist *args)
{
    const char *filename = args->items[1];
    const char *offset_text = args->items[2];
    char path[OPEN_FILE_PATH_LEN];
    char *end;
    unsigned long long new_offset;
    OpenFile *file;

    snprintf(path, sizeof(path), "%s/%s",
             img->cwd_path, filename);

    file = open_file_find(path);

    if (file == NULL) {
        printf("Error: file '%s' is not open\n", filename);
        return CMD_CONTINUE;
    }

    if (offset_text[0] == '-') {
        printf("Error: offset cannot be negative\n");
        return CMD_CONTINUE;
    }

    errno = 0;
    new_offset = strtoull(offset_text, &end, 10);

    if (errno != 0 || end == offset_text || *end != '\0') {
        printf("Error: invalid offset\n");
        return CMD_CONTINUE;
    }

    if (new_offset > file->file_size) {
        printf("Error: offset is past the end of the file\n");
        return CMD_CONTINUE;
    }

    file->offset = new_offset;

    printf("Offset for '%s' set to %llu\n",
           filename, new_offset);

    return CMD_CONTINUE;
}

/* Part 4: read data from an open file. */
int cmd_read(Fat32Image *img, tokenlist *args)
{
    const char *filename = args->items[1];
    const char *size_text = args->items[2];
    char path[OPEN_FILE_PATH_LEN];
    char *end;
    unsigned long long requested;
    unsigned long long remaining;
    unsigned long long total_read = 0;
    uint64_t offset;
    uint32_t cluster;
    uint32_t next_cluster;
    size_t chunk;
    size_t in_cluster;
    size_t to_read;
    unsigned char *buffer;
    OpenFile *file;

    snprintf(path, sizeof(path), "%s/%s",
             img->cwd_path, filename);

    file = open_file_find(path);

    if (file == NULL) {
        printf("Error: file '%s' is not open\n", filename);
        return CMD_CONTINUE;
    }

    if (strchr(file->mode, 'r') == NULL) {
        printf("Error: file '%s' is not open for reading\n", filename);
        return CMD_CONTINUE;
    }

    if (size_text[0] == '-') {
        printf("Error: read size cannot be negative\n");
        return CMD_CONTINUE;
    }

    errno = 0;
    requested = strtoull(size_text, &end, 10);

    if (errno != 0 || end == size_text || *end != '\0') {
        printf("Error: invalid read size\n");
        return CMD_CONTINUE;
    }

    if (requested == 0 || file->offset >= file->file_size) {
        printf("No data to read\n");
        return CMD_CONTINUE;
    }

    remaining = file->file_size - file->offset;

    if (requested > remaining)
        requested = remaining;

    if (requested > SIZE_MAX) {
        printf("Error: requested read is too large\n");
        return CMD_CONTINUE;
    }

    to_read = (size_t)requested;
    buffer = malloc(to_read);

    if (buffer == NULL) {
        printf("Error: unable to allocate read buffer\n");
        return CMD_CONTINUE;
    }

    cluster = file->first_cluster;
    offset = file->offset;

    /* Find the cluster containing the current file offset. */
    remaining = offset / img->bytes_per_cluster;

    while (remaining > 0) {
        if (!fat32_valid_cluster(img, cluster) ||
            fat32_read_fat_entry(img, cluster, &next_cluster) != 0) {
            free(buffer);
            printf("Error: invalid file cluster chain\n");
            return CMD_CONTINUE;
        }

        if (fat32_is_end_of_chain(next_cluster) ||
            !fat32_valid_cluster(img, next_cluster)) {
            free(buffer);
            printf("Error: invalid file cluster chain\n");
            return CMD_CONTINUE;
        }

        cluster = next_cluster;
        remaining--;
    }

    in_cluster = (size_t)(offset % img->bytes_per_cluster);
    remaining = requested;

    /* Read the requested bytes, following the FAT chain as needed. */
    while (remaining > 0) {
        chunk = img->bytes_per_cluster - in_cluster;

        if ((unsigned long long)chunk > remaining)
            chunk = (size_t)remaining;

        if (!fat32_valid_cluster(img, cluster) ||
            fat32_read(img,
                       fat32_cluster_offset(img, cluster) + in_cluster,
                       buffer + total_read, chunk) != 0) {
            free(buffer);
            printf("Error: failed to read file data\n");
            return CMD_CONTINUE;
        }

        total_read += chunk;
        remaining -= chunk;
        in_cluster = 0;

        if (remaining > 0) {
            if (fat32_read_fat_entry(img, cluster, &next_cluster) != 0 ||
                fat32_is_end_of_chain(next_cluster) ||
                !fat32_valid_cluster(img, next_cluster)) {
                free(buffer);
                printf("Error: invalid file cluster chain\n");
                return CMD_CONTINUE;
            }

            cluster = next_cluster;
        }
    }

    fwrite(buffer, 1, (size_t)total_read, stdout);
    printf("\n");

    file->offset += total_read;

    free(buffer);
    return CMD_CONTINUE;
}

