
#include "commands.h"
#include "directory.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

/*
 * Converts a filename into the FAT32 8.3 short-name format.
 * Returns 0 on success, -1 if the name is invalid.
 */
static int encode_name(const char *name, uint8_t out[11])
{
    const char *dot = strchr(name, '.');
    size_t base_len;
    size_t ext_len = 0;
    size_t i;

    memset(out, ' ', 11);

    base_len = dot ? (size_t)(dot - name) : strlen(name);
    if (dot)
        ext_len = strlen(dot + 1);

    if (base_len == 0 || base_len > 8 || ext_len > 3)
        return -1;

    if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0)
        return -1;

    if (dot && (strchr(dot + 1, '.') != NULL || ext_len == 0))
        return -1;

    for (i = 0; i < base_len; i++) {
        unsigned char c = (unsigned char)name[i];

        if (!isalnum(c) && c != '_' && c != '-')
            return -1;

        out[i] = (uint8_t)toupper(c);
    }

    for (i = 0; i < ext_len; i++) {
        unsigned char c = (unsigned char)dot[1 + i];

        if (!isalnum(c) && c != '_' && c != '-')
            return -1;

        out[8 + i] = (uint8_t)toupper(c);
    }

    return 0;
}


/* Initializes a new FAT32 directory entry. */
static void init_dir_entry(DirEntry *entry, const uint8_t name[11],
                           uint8_t attributes, uint32_t cluster,
                           uint32_t size)
{
    memset(entry, 0, sizeof(*entry));

    memcpy(entry->DIR_Name, name, 11);
    entry->DIR_Attr = attributes;
    entry->DIR_FstClusHI = (uint16_t)(cluster >> 16);
    entry->DIR_FstClusLO = (uint16_t)(cluster & 0xFFFF);
    entry->DIR_FileSize = size;
}

/* Initializes a newly allocated cluster with zeroes. */
static int clear_cluster(Fat32Image *img, uint32_t cluster)
{
    uint8_t *zeros = calloc(1, img->bytes_per_cluster);

    if (zeros == NULL) {
        printf("Error: unable to allocate memory\n");
        return -1;
    }

    int rc = fat32_write(img, fat32_cluster_offset(img, cluster),
                         zeros, img->bytes_per_cluster);

    free(zeros);
    return rc;
}

/* Allocates a cluster, marks it as end-of-chain, and clears its contents. */
static int allocate_cluster(Fat32Image *img, uint32_t *cluster)
{
    if (fat32_find_free_cluster(img, cluster) != 0)
        return -1;

    if (fat32_write_fat_entry(img, *cluster, FAT_EOC_MIN) != 0)
        return -1;

    if (clear_cluster(img, *cluster) != 0) {
        fat32_write_fat_entry(img, *cluster, 0);
        return -1;
    }

    return 0;
}


int cmd_mkdir(Fat32Image *img, tokenlist *args)
{
    const char *dirname = args->items[1];
    uint8_t name[11];
    uint32_t new_cluster;
    uint32_t parent_cluster = img->cwd_cluster;
    DirEntry existing;
    DirEntry dot_entry;
    DirEntry dotdot_entry;
    DirEntry new_entry;
    uint64_t free_offset;
    DirIter it;
    int rc;

    /* Validate and encode the directory name. */
    if (encode_name(dirname, name) != 0) {
        printf("Error: invalid directory name '%s'\n", dirname);
        return CMD_CONTINUE;
    }

    /* Check whether a file or directory with this name already exists. */
    rc = dir_find(img, parent_cluster, dirname, &existing, NULL);

    if (rc < 0)
        return CMD_CONTINUE;

    if (rc == 1) {
        printf("Error: '%s' already exists\n", dirname);
        return CMD_CONTINUE;
    }

    /* Find an available directory-entry slot. */
    dir_iter_init(&it, img, parent_cluster);

    while ((rc = dir_iter_next(&it, &existing, &free_offset)) == 1)
        ;

    if (rc < 0)
        return CMD_CONTINUE;

    /*
     * If the directory ended at a cluster boundary, we need another
     * cluster to hold the new entry.
     */
    if (existing.DIR_Name[0] != DIR_ENTRY_END) {
        printf("Error: directory has no available entry slot\n");
        return CMD_CONTINUE;
    }

    /* Allocate and clear a cluster for the new directory. */
    if (allocate_cluster(img, &new_cluster) != 0)
        return CMD_CONTINUE;

    init_dir_entry(&dot_entry, (const uint8_t *)".          ",
               ATTR_DIRECTORY, new_cluster, 0);

    init_dir_entry(&dotdot_entry, (const uint8_t *)"..         ",
               ATTR_DIRECTORY,
               parent_cluster == img->root_cluster ? 0 : parent_cluster,
               0);

    if (fat32_write(img, fat32_cluster_offset(img, new_cluster),
                    &dot_entry, sizeof(dot_entry)) != 0 ||
        fat32_write(img, fat32_cluster_offset(img, new_cluster) +
                    DIR_ENTRY_SIZE, &dotdot_entry, sizeof(dotdot_entry)) != 0) {
        fat32_write_fat_entry(img, new_cluster, 0);
        return CMD_CONTINUE;
    }

    /* Add the new directory entry to the parent directory. */
    init_dir_entry(&new_entry, name, ATTR_DIRECTORY, new_cluster, 0);

    if (fat32_write(img, free_offset, &new_entry, sizeof(new_entry)) != 0) {
        fat32_write_fat_entry(img, new_cluster, 0);
        return CMD_CONTINUE;
    }

    printf("Directory '%s' created successfully\n", dirname);
    return CMD_CONTINUE;
}


int cmd_creat(Fat32Image *img, tokenlist *args)
{
    const char *filename = args->items[1];
    uint8_t name[11];
    DirEntry existing;
    DirEntry new_entry;
    DirIter it;
    uint64_t free_offset = 0;
    int rc;
    bool found_slot = false;

    /* Validate the filename. */
    if (encode_name(filename, name) != 0) {
        printf("Error: invalid filename '%s'\n", filename);
        return CMD_CONTINUE;
    }

    /* Check whether a file or directory already has this name. */
    rc = dir_find(img, img->cwd_cluster, filename, &existing, NULL);

    if (rc < 0)
        return CMD_CONTINUE;

    if (rc == 1) {
        printf("Error: '%s' already exists\n", filename);
        return CMD_CONTINUE;
    }

    /* Search for an available directory-entry slot. */
    dir_iter_init(&it, img, img->cwd_cluster);

    while ((rc = dir_iter_next(&it, &existing, &free_offset)) == 1) {
        if (existing.DIR_Name[0] == DIR_ENTRY_DELETED) {
            found_slot = true;
            break;
        }
    }

    if (rc < 0)
        return CMD_CONTINUE;

    /* The end marker is also an available slot. */
    if (!found_slot && rc == 0 &&
        existing.DIR_Name[0] == DIR_ENTRY_END) {
        found_slot = true;
    }

    if (!found_slot) {
        printf("Error: directory has no available entry slot\n");
        return CMD_CONTINUE;
    }

    /* Create an empty regular file (archive attribute). */
    init_dir_entry(&new_entry, name, ATTR_ARCHIVE, 0, 0);

    if (fat32_write(img, free_offset, &new_entry, sizeof(new_entry)) != 0)
        return CMD_CONTINUE;

    printf("File '%s' created successfully\n", filename);
    return CMD_CONTINUE;
}

