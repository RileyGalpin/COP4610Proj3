#include "commands.h"
#include "directory.h"
#include "open_files.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* FAT short names are stored upper-case and space-padded in 8.3 format. - AI Written utility*/
static int encode_short_name(const char *name, uint8_t out[11])
{
    const char *dot = strchr(name, '.');
    size_t base_len = dot != NULL ? (size_t)(dot - name) : strlen(name);
    size_t ext_len = dot != NULL ? strlen(dot + 1) : 0;
    size_t i;

    memset(out, ' ', 11);
    if (base_len == 0 || base_len > 8 || ext_len > 3 ||
        strcmp(name, ".") == 0 || strcmp(name, "..") == 0 ||
        (dot != NULL && (strchr(dot + 1, '.') != NULL || ext_len == 0)))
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

static int path_equal_ignore_case(const char *left, const char *right) 
// simple AI-wrirtten utility to compare two paths ignoring case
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

/* Open-file paths are compared case-insensitively, like FAT directory names. */
static OpenFile *find_open_path(const char *path)
{
    size_t i;

    for (i = 0; i < MAX_OPEN_FILES; i++) {
        OpenFile *file = open_file_at(i);
        if (file != NULL && path_equal_ignore_case(file->path, path))
            return file;
    }
    return NULL;
}

/* Collecting first lets callers reject a corrupt or cyclic chain before changing it. */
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
            printf("Error: invalid cluster in file chain\n");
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
            printf("Error: invalid next cluster in file chain\n");
            free(clusters);
            return -1;
        }
        cluster = next;
    }

    printf("Error: file cluster chain loops or is too long\n");
    free(clusters);
    return -1;
}

static void release_new_clusters(Fat32Image *img, const uint32_t *clusters,
                                 size_t count)
    // This function releases newly allocated clusters in case of an error during file write operations.
    // releasing means marking them as free in the FAT table.
{
    size_t i;
    for (i = 0; i < count; i++)
        fat32_write_fat_entry(img, clusters[i], 0);
}

/*
 * write FILE "STRING": grow the FAT chain only as far as the resulting size
 * requires. Existing data clusters are retained; only newly allocated clusters
 * are zeroed, so bytes beyond the new EOF cannot expose stale image contents.
 */
int cmd_write(Fat32Image *img, tokenlist *args)
{
    const char *filename = args->items[1];
    const char *quoted_text = args->items[2];
    size_t token_len = strlen(quoted_text);
    const char *text;
    size_t text_len;
    char path[OPEN_FILE_PATH_LEN];
    DirEntry entry;
    OpenFile *file;
    uint64_t entry_offset;
    uint64_t end_offset;



    uint64_t required_clusters;
    uint32_t *chain = NULL;
    size_t chain_count = 0;


    uint32_t *new_clusters = NULL;
    size_t new_count = 0;
    size_t i;
    int rc;

    if (token_len < 2 || quoted_text[0] != '"' || quoted_text[token_len - 1] != '"') {
        printf("Error: write string must be enclosed in double quotes\n");
        return CMD_CONTINUE;
    }
    text = quoted_text + 1;
    text_len = token_len - 2;

    if (make_path(img, filename, path) != 0) {
        printf("Error: file path is too long\n");
        return CMD_CONTINUE;
    }
    file = find_open_path(path);
    if (file == NULL) {
        printf("Error: file '%s' is not open\n", filename);
        return CMD_CONTINUE;
    }
    if (strchr(file->mode, 'w') == NULL) {
        printf("Error: file '%s' is not open for writing\n", filename);
        return CMD_CONTINUE;
    }

    rc = dir_find(img, img->cwd_cluster, filename, &entry, &entry_offset);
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

    if (text_len == 0)
        return CMD_CONTINUE;
    end_offset = file->offset + text_len;
    if (end_offset > UINT32_MAX || end_offset < file->offset) {
        printf("Error: resulting file is too large for FAT32\n");
        return CMD_CONTINUE;
    }
    required_clusters = (end_offset + img->bytes_per_cluster - 1) /
                        img->bytes_per_cluster;
    if (required_clusters > img->count_of_clusters) {
        printf("Error: not enough data clusters for this write\n");
        return CMD_CONTINUE;
    }

    if (collect_chain(img, dir_entry_cluster(&entry), &chain, &chain_count) != 0)
        return CMD_CONTINUE;
    if (chain_count < (entry.DIR_FileSize + img->bytes_per_cluster - 1) /
                      img->bytes_per_cluster) {
        printf("Error: file size is larger than its cluster chain\n");
        free(chain);
        return CMD_CONTINUE;
    }

    if (required_clusters > chain_count) {
        uint64_t needed = required_clusters - chain_count;
        uint32_t current;
        uint8_t *zeros;

        if (needed > SIZE_MAX / sizeof(*new_clusters)) {
            printf("Error: requested file extension is too large\n");
            free(chain);
            return CMD_CONTINUE;
        }
        new_count = (size_t)needed;
        new_clusters = malloc(new_count * sizeof(*new_clusters));
        if (new_clusters == NULL) {
            printf("Error: unable to allocate memory for new clusters\n");
            free(chain);
            return CMD_CONTINUE;
        }

        /* Preflight free space before changing the FAT, avoiding partial allocation. 
         We need to ensure we have enough free clusters before modifying the FAT. */
        i = 0;
        for (current = 2; current <= img->count_of_clusters + 1 && i < new_count; current++) {
            uint32_t value;
            if (fat32_read_fat_entry(img, current, &value) != 0) {
                free(new_clusters);
                free(chain);
                return CMD_CONTINUE;
            }
            if (value == 0)
                new_clusters[i++] = current;
        }
        if (i != new_count) {
            printf("Error: no free clusters available\n");
            free(new_clusters);
            free(chain);
            return CMD_CONTINUE;
        }

        zeros = calloc(1, img->bytes_per_cluster);
        if (zeros == NULL) {
            printf("Error: unable to allocate cluster buffer\n");
            free(new_clusters);
            free(chain);
            return CMD_CONTINUE;
        }
        for (i = 0; i < new_count; i++) {
            if (fat32_write(img, fat32_cluster_offset(img, new_clusters[i]),
                            zeros, img->bytes_per_cluster) != 0) {
                free(zeros);
                free(new_clusters);
                free(chain);
                return CMD_CONTINUE;
            }
        }
        free(zeros);

        for (i = 0; i < new_count; i++) {
            uint32_t next = i + 1 < new_count ? new_clusters[i + 1] : FAT_EOC_MIN;
            if (fat32_write_fat_entry(img, new_clusters[i], next) != 0) {
                release_new_clusters(img, new_clusters, new_count);
                free(new_clusters);
                free(chain);
                return CMD_CONTINUE;
            }
        }
        if (chain_count > 0 &&
            fat32_write_fat_entry(img, chain[chain_count - 1], new_clusters[0]) != 0) {
            fat32_write_fat_entry(img, chain[chain_count - 1], FAT_EOC_MIN);
            release_new_clusters(img, new_clusters, new_count);
            free(new_clusters);
            free(chain);
            return CMD_CONTINUE;
        }

        {
            uint32_t *grown = realloc(chain, required_clusters * sizeof(*chain));
            if (grown == NULL) {
                if (chain_count > 0)
                    fat32_write_fat_entry(img, chain[chain_count - 1], FAT_EOC_MIN);
                release_new_clusters(img, new_clusters, new_count);
                free(new_clusters);
                free(chain);
                printf("Error: unable to grow file cluster list\n");
                return CMD_CONTINUE;
            }
            chain = grown;
        }
        memcpy(chain + chain_count, new_clusters, new_count * sizeof(*chain));
        chain_count += new_count;
    }

    /* Write cluster-by-cluster because file data is not contiguous in the image. */
    {
        uint64_t position = file->offset;
        size_t written = 0;
        while (written < text_len) {
            size_t chain_index = (size_t)(position / img->bytes_per_cluster);
            size_t in_cluster = (size_t)(position % img->bytes_per_cluster);
            size_t chunk = img->bytes_per_cluster - in_cluster;

            if (chunk > text_len - written)
                chunk = text_len - written;
            if (chain_index >= chain_count ||
                fat32_write(img, fat32_cluster_offset(img, chain[chain_index]) + in_cluster,
                            text + written, chunk) != 0) {
                if (new_count > 0) {
                    if (chain_count > new_count)
                        fat32_write_fat_entry(img, chain[chain_count - new_count - 1],
                                              FAT_EOC_MIN);
                    release_new_clusters(img, new_clusters, new_count);
                }
                free(new_clusters);
                free(chain);
                return CMD_CONTINUE;
            }
            written += chunk;
            position += chunk;
        }
    }

    /* Publish size and first cluster only after the data and FAT chain are ready. */
    entry.DIR_FileSize = end_offset > entry.DIR_FileSize
                             ? (uint32_t)end_offset : entry.DIR_FileSize;
    entry.DIR_FstClusHI = (uint16_t)(chain[0] >> 16);
    entry.DIR_FstClusLO = (uint16_t)(chain[0] & 0xFFFF);
    if (fat32_write(img, entry_offset, &entry, sizeof(entry)) != 0) {
        printf("Error: could not update the file's directory entry\n");
        if (new_count > 0) {
            if (chain_count > new_count)
                fat32_write_fat_entry(img, chain[chain_count - new_count - 1], FAT_EOC_MIN);
            release_new_clusters(img, new_clusters, new_count);
        }
        free(new_clusters);
        free(chain);
        return CMD_CONTINUE;
    }

    file->first_cluster = chain[0];
    file->file_size = entry.DIR_FileSize;

    file->offset = end_offset;
    printf("Wrote %zu bytes to '%s'\n", text_len, filename);

    free(new_clusters);
    free(chain);
    return CMD_CONTINUE;
}

/* Find deleted/end-marker space, extending a full destination directory if needed. */
static int find_directory_slot(Fat32Image *img, uint32_t dir_cluster,
                               uint64_t *slot_offset)
{
    uint32_t cluster = dir_cluster;
    uint32_t steps;
    uint32_t entries_per_cluster = img->bytes_per_cluster / DIR_ENTRY_SIZE;
    int reached_end = 0;

    for (steps = 0; steps < img->count_of_clusters; steps++) {
        uint32_t index;
        uint32_t next;
        if (!fat32_valid_cluster(img, cluster)) {
            printf("Error: destination directory has an invalid cluster\n");
            return -1;
        }
        for (index = 0; index < entries_per_cluster; index++) {
            DirEntry entry;
            uint64_t offset = fat32_cluster_offset(img, cluster) +
                              (uint64_t)index * DIR_ENTRY_SIZE;
            if (fat32_read(img, offset, &entry, sizeof(entry)) != 0)
                return -1;
            if (entry.DIR_Name[0] == DIR_ENTRY_DELETED ||
                entry.DIR_Name[0] == DIR_ENTRY_END) {
                *slot_offset = offset;
                return 0;
            }
        }
        if (fat32_read_fat_entry(img, cluster, &next) != 0)
            return -1;
        if (fat32_is_end_of_chain(next)) {
            reached_end = 1;
            break;
        }
        cluster = next;
    }

    if (!reached_end) {
        printf("Error: destination directory cluster chain loops\n");
        return -1;
    }

    /* A fresh zeroed cluster starts with a valid end-of-directory marker. */
    {
        uint32_t new_cluster;
        uint8_t *zeros = calloc(1, img->bytes_per_cluster);
        if (zeros == NULL) {
            printf("Error: unable to allocate directory cluster buffer\n");
            return -1;
        }
        if (fat32_find_free_cluster(img, &new_cluster) != 0) {
            free(zeros);
            return -1;
        }
        if (fat32_write(img, fat32_cluster_offset(img, new_cluster),
                        zeros, img->bytes_per_cluster) != 0 ||
            fat32_write_fat_entry(img, new_cluster, FAT_EOC_MIN) != 0) {
            fat32_write_fat_entry(img, new_cluster, 0);
            free(zeros);
            return -1;
        }
        free(zeros);
        if (fat32_write_fat_entry(img, cluster, new_cluster) != 0) {
            fat32_write_fat_entry(img, new_cluster, 0);
            return -1;
        }
        *slot_offset = fat32_cluster_offset(img, new_cluster);
    }
    return 0;
}

static int open_file_is_within(const char *directory_path)  // AI-written utility function to check if any open file is within the specified directory path
// This function checks if ANY open file is within the specified directory path.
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
        if (j == prefix_len && file->path[j] == '/')
            return 1;
    }
    return 0;
}

/*
 * mv SOURCE DESTINATION: an existing directory means "move into it"; otherwise
 * DESTINATION is treated as a new short name in the current directory.
 */
int cmd_mv(Fat32Image *img, tokenlist *args)
{
    const char *source_name = args->items[1];
    const char *destination_name = args->items[2];
    DirEntry source;
    DirEntry destination;
    uint64_t source_offset;
    uint64_t destination_offset;
    uint32_t destination_cluster = img->cwd_cluster;

    char source_path[OPEN_FILE_PATH_LEN];
    char source_display[DIR_NAME_BUF];
    uint8_t new_short_name[11];
    int into_directory = 0;
    int rc;

    rc = dir_find(img, img->cwd_cluster, source_name, &source, &source_offset);
    if (rc < 0)
        return CMD_CONTINUE;
    if (rc == 0) {
        printf("Error: '%s' does not exist\n", source_name);
        return CMD_CONTINUE;
    }
    dir_entry_name(&source, source_display);
    if (strcmp(source_display, ".") == 0 || strcmp(source_display, "..") == 0) {
        printf("Error: cannot move '.' or '..'\n");
        return CMD_CONTINUE;
    }
    if (make_path(img, source_display, source_path) != 0) {
        printf("Error: source path is too long\n");
        return CMD_CONTINUE;
    }
    if (!dir_entry_is_directory(&source) && find_open_path(source_path) != NULL) {
        printf("Error: file '%s' must be closed before it can be moved\n", source_name);
        return CMD_CONTINUE;
    }
    if (dir_entry_is_directory(&source) && open_file_is_within(source_path)) {
        printf("Error: files in directory '%s' must be closed before it can be moved\n",
               source_name);
        return CMD_CONTINUE;
    }
    if (dir_entry_is_directory(&source) &&
        !fat32_valid_cluster(img, dir_entry_cluster(&source))) {
        printf("Error: source directory has an invalid cluster\n");
        return CMD_CONTINUE;
    }

    rc = dir_find(img, img->cwd_cluster, destination_name, &destination, NULL);
    if (rc < 0)
        return CMD_CONTINUE;
    if (rc == 1) {
        if (!dir_entry_is_directory(&destination)) {
            printf("Error: destination '%s' is a file\n", destination_name);
            return CMD_CONTINUE;
        }
        destination_cluster = dir_entry_cluster(&destination);
        if (!fat32_valid_cluster(img, destination_cluster)) {
            printf("Error: destination directory has an invalid cluster\n");
            return CMD_CONTINUE;
        }
        if (dir_entry_is_directory(&source) &&
            destination_cluster == dir_entry_cluster(&source)) {
            printf("Error: a directory cannot be moved into itself\n");
            return CMD_CONTINUE;
        }
        dir_entry_name(&source, source_display);
        {
            DirEntry collision;
            rc = dir_find(img, destination_cluster, source_display, &collision, NULL);
            if (rc < 0)
                return CMD_CONTINUE;
            if (rc == 1) {
                printf("Error: '%s' already exists in destination directory\n", source_display);
                return CMD_CONTINUE;
            }
        }
        into_directory = 1;
    } else if (encode_short_name(destination_name, new_short_name) != 0) {
        printf("Error: invalid destination name '%s'\n", destination_name);
        return CMD_CONTINUE;
    }

    if (!into_directory) {
        /* A rename stays in place, so rewriting this entry avoids a temporary duplicate. */
        memcpy(source.DIR_Name, new_short_name, sizeof(source.DIR_Name));
        if (fat32_write(img, source_offset, &source, sizeof(source)) != 0)
            return CMD_CONTINUE;
        printf("Renamed '%s' to '%s'\n", source_name, destination_name);
        return CMD_CONTINUE;
    }

    if (find_directory_slot(img, destination_cluster, &destination_offset) != 0)
        return CMD_CONTINUE;

    {
        DirEntry old_slot;
        DirEntry dotdot;
        DirEntry original_dotdot;
        uint64_t dotdot_offset = 0;
        uint32_t source_cluster = dir_entry_cluster(&source);
        int dotdot_changed = 0;

        if (fat32_read(img, destination_offset, &old_slot, sizeof(old_slot)) != 0)
            return CMD_CONTINUE;
        if (fat32_write(img, destination_offset, &source, sizeof(source)) != 0)
            return CMD_CONTINUE;

        /* FAT subdirectories store their parent in the second entry, "..". */
        if (dir_entry_is_directory(&source) && destination_cluster != img->cwd_cluster) {
            char parent_name[DIR_NAME_BUF];
            dotdot_offset = fat32_cluster_offset(img, source_cluster) + DIR_ENTRY_SIZE;
            if (fat32_read(img, dotdot_offset, &dotdot, sizeof(dotdot)) != 0) {
                fat32_write(img, destination_offset, &old_slot, sizeof(old_slot));
                return CMD_CONTINUE;
            }
            dir_entry_name(&dotdot, parent_name);
            if (strcmp(parent_name, "..") != 0) {
                fat32_write(img, destination_offset, &old_slot, sizeof(old_slot));
                printf("Error: source directory is missing its '..' entry\n");
                return CMD_CONTINUE;
            }
            original_dotdot = dotdot;
            dotdot.DIR_FstClusHI = (uint16_t)(destination_cluster == img->root_cluster
                                                  ? 0 : destination_cluster >> 16);
            dotdot.DIR_FstClusLO = (uint16_t)(destination_cluster == img->root_cluster
                                                  ? 0 : destination_cluster & 0xFFFF);
            if (fat32_write(img, dotdot_offset, &dotdot, sizeof(dotdot)) != 0) {
                fat32_write(img, destination_offset, &old_slot, sizeof(old_slot));
                return CMD_CONTINUE;
            }
            dotdot_changed = 1;
        }

        {
            uint8_t deleted = DIR_ENTRY_DELETED;
            if (fat32_write(img, source_offset, &deleted, sizeof(deleted)) != 0) {
                if (dotdot_changed) {
                    fat32_write(img, dotdot_offset, &original_dotdot, sizeof(original_dotdot));
                }
                fat32_write(img, destination_offset, &old_slot, sizeof(old_slot));
                return CMD_CONTINUE;
            }
        }
    }

    printf("Moved '%s' into '%s'\n", source_name, destination_name);
    return CMD_CONTINUE;
}