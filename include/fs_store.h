#ifndef UBIFS_FS_STORE_S
#define UBIFS_FS_STORE_S

/**
 * @brief Stores a data record in a flash image
 *
 * @param[in] fd File descriptor of the flash image
 * @param[in] header_slot Page number where the page header will be stored
 * @param[in] header Pointer to the page header structure to store
 * @param[in] payload Pointer to the payload data
 *
 * @return 0 on success, or -1 if an error occurs and errno is set
 */
int fs_store_data_record(int fd, size_t header_slot,
                         const PageHeader *header,
                         const unsigned char *payload);

/**
 * @brief Loads a data record from a flash image
 *
 * @param[in] fd File descriptor of the flash image
 * @param[in] header_slot Page number where the page header is stored
 * @param[out] header Pointer to the structure that will receive the decoded page header
 * @param[out] payload Pointer to the buffer that will receive the payload data
 *
 * @return 0 on success, or -1 if an error occurs and errno is set
 */
int fs_load_data_record(int fd, size_t header_slot,
                        PageHeader *header,
                        unsigned char *payload);

int fs_append_record(int fd, FsAllocator *allocator,
                     const PageHeader *header,
                     const unsigned char *payload,
                     size_t *stored_header_slot);

#endif