#include "commands.h"
#include "directory.h"
#include "open_files.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int path_equal_ignore_case(const char *left, const char *right)
{
    while (*left != '\0' && *right != '\0') {
        if (toupper((unsigned char)*left) != toupper((unsigned char)*right))
            return 0;
        left++;
        right++;
    }
    return *left == *right;
}

static int make_path(const Fat32Image *img, const char *name,
                     char path[OPEN_FILE_PATH_LEN])
{
    int written = snprintf(path, OPEN_FILE_PATH_LEN, "%s/%s", img->cwd_path, name);
    return written >= 0 && written < OPEN_FILE_PATH_LEN ? 0 : -1;
}

static int open_file_is_within(const char *directory_path)
{
    size_t i;
    size_t prefix_len = strlen(directory_path);

    for (i = 0; i < MAX_OPEN_FILES; i++) {
        OpenFile *file = open_file_at(i);
        size_t j;
        if (file == NULL)
            continue;
        for (j = 0; j < prefix_len && file->path[j] != '\0'; j++) {
            if (toupper((unsigned char)file->path[j]) !=
                toupper((unsigned char)directory_path[j]))
                break;
        }
        /* Require a slash boundary so /A does not accidentally match /ABC. */
        if (j == prefix_len && file->path[j] == '/')
            return 1;
    }
    return 0;
}

/* Validate and retain the chain before any FAT entries are cleared. */
static int collect_chain(Fat32Image *img, uint32_t first_cluster,
                         uint32_t **clusters_out, size_t *count_out)
{
    uint32_t *clusters = NULL;
    size_t count = 0;
    size_t capacity = 0;
    uint32_t cluster = first_cluster;

    *clusters_out = NULL;
    *count_out = 0;
    if (first_cluster == 0)
        return 0;

    while (count < img->count_of_clusters) {
        uint32_t next;
        uint32_t *grown;

        if (!fat32_valid_cluster(img, cluster)) {
            printf("Error: invalid cluster in target chain\n");
            free(clusters);
            return -1;
        }
        if (count == capacity) {
            size_t new_capacity = capacity == 0 ? 8 : capacity * 2;
            if (new_capacity > img->count_of_clusters)
                new_capacity = img->count_of_clusters;
            grown = realloc(clusters, new_capacity * sizeof(*clusters));
            if (grown == NULL) {
                printf("Error: unable to allocate memory for cluster chain\n");
                free(clusters);
                return -1;
            }
            clusters = grown;
            capacity = new_capacity;
        }
        clusters[count++] = cluster;
        if (fat32_read_fat_entry(img, cluster, &next) != 0) {
            free(clusters);
            return -1;
        }
        if (fat32_is_end_of_chain(next)) {
            *clusters_out = clusters;
            *count_out = count;
            return 0;
        }
        if (!fat32_valid_cluster(img, next)) {
            printf("Error: invalid next cluster in target chain\n");
            free(clusters);
            return -1;
        }
        cluster = next;
    }

    printf("Error: target cluster chain loops or is too long\n");
    free(clusters);
    return -1;
}

/* Restore a chain if a later image write fails after some FAT entries were freed. */
static void restore_chain(Fat32Image *img, const uint32_t *clusters, size_t count)
{
    size_t i;
    for (i = 0; i < count; i++) {
        uint32_t next = i + 1 < count ? clusters[i + 1] : FAT_EOC_MIN;
        fat32_write_fat_entry(img, clusters[i], next);
    }
}

static int remove_entry_and_chain(Fat32Image *img, uint64_t entry_offset,
                                  const DirEntry *entry)
{
    uint32_t *clusters = NULL;
    size_t count = 0;
    size_t i;
    uint8_t deleted = DIR_ENTRY_DELETED;

    if (collect_chain(img, dir_entry_cluster(entry), &clusters, &count) != 0)
        return -1;

    /* Remove data ownership first and if that fails, restore the original chain. */
    for (i = 0; i < count; i++) {
        if (fat32_write_fat_entry(img, clusters[i], 0) != 0) {
            restore_chain(img, clusters, count);
            free(clusters);
            return -1;
        }
    }

    if (fat32_write(img, entry_offset, &deleted, sizeof(deleted)) != 0) {
        restore_chain(img, clusters, count);
        free(clusters);
        return -1;
    }

    /* FAT marks freed space; clearing the old bytes is unnecessary and slower. */
    free(clusters);
    return 0;
}

/* rm FILE removes the directory reference and releases all clusters it owned. */
int cmd_rm(Fat32Image *img, tokenlist *args)
{
    const char *filename = args->items[1];
    char path[OPEN_FILE_PATH_LEN];
    DirEntry entry;
    uint64_t entry_offset;
    int rc; // rc is return code

    rc = dir_find(img, img->cwd_cluster, filename, &entry, &entry_offset);
    if (rc < 0)
        return CMD_CONTINUE;
    if (rc == 0) {
        printf("Error: file '%s' does not exist\n", filename);
        return CMD_CONTINUE;
    }
    if (dir_entry_is_directory(&entry)) {
        printf("Error: '%s' is a directory; use rmdir for directories\n", filename);
        return CMD_CONTINUE;
    }
    if (make_path(img, filename, path) != 0) {
        printf("Error: file path is too long\n");
        return CMD_CONTINUE;
    }
    {
        size_t i;
        for (i = 0; i < MAX_OPEN_FILES; i++) {
            OpenFile *file = open_file_at(i);
            if (file != NULL && path_equal_ignore_case(file->path, path)) {
                printf("Error: file '%s' is open\n", filename);
                return CMD_CONTINUE;
            }
        }
    }

    if (remove_entry_and_chain(img, entry_offset, &entry) == 0)
        printf("File '%s' deleted\n", filename);
    return CMD_CONTINUE;
}

/* rmdir accepts only empty directories and protects any open file below them. */
int cmd_rmdir(Fat32Image *img, tokenlist *args)
{
    const char *dirname = args->items[1];
    char path[OPEN_FILE_PATH_LEN];
    char entry_name[DIR_NAME_BUF];
    DirEntry entry;
    DirEntry child;
    DirIter it;
    uint64_t entry_offset;
    uint64_t child_offset;
    int rc;

    if (strcmp(dirname, ".") == 0 || strcmp(dirname, "..") == 0) {
        printf("Error: cannot remove '.' or '..'\n");
        return CMD_CONTINUE;
    }
    rc = dir_find(img, img->cwd_cluster, dirname, &entry, &entry_offset);
    if (rc < 0)
        return CMD_CONTINUE;
    if (rc == 0) {
        printf("Error: directory '%s' does not exist\n", dirname);
        return CMD_CONTINUE;
    }
    if (!dir_entry_is_directory(&entry)) {
        printf("Error: '%s' is not a directory\n", dirname);
        return CMD_CONTINUE;
    }
    if (!fat32_valid_cluster(img, dir_entry_cluster(&entry))) {
        printf("Error: directory '%s' has an invalid cluster\n", dirname);
        return CMD_CONTINUE;
    }
    if (make_path(img, dirname, path) != 0) {
        printf("Error: directory path is too long\n");
        return CMD_CONTINUE;
    }
    if (open_file_is_within(path)) {
        printf("Error: a file in directory '%s' is open\n", dirname);
        return CMD_CONTINUE;
    }

    dir_iter_init(&it, img, dir_entry_cluster(&entry));
    while ((rc = dir_iter_next(&it, &child, &child_offset)) == 1) {
        if (!dir_entry_is_listed(&child))
            continue;
        dir_entry_name(&child, entry_name);
        if (strcmp(entry_name, ".") != 0 && strcmp(entry_name, "..") != 0) {
            printf("Error: directory '%s' is not empty\n", dirname);
            return CMD_CONTINUE;
        }
    }
    if (rc < 0)
        return CMD_CONTINUE;

    if (remove_entry_and_chain(img, entry_offset, &entry) == 0)
        printf("Directory '%s' removed\n", dirname);
    return CMD_CONTINUE;
}