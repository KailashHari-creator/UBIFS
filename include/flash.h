#ifndef UBIFS_FLASH_S
#define UBIFS_FLASH_S

#include <stddef.h>

#define FLASH_PAGE_SIZE 4096
#define FLASH_IMAGE_SIZE 1048576
#define FLASH_PAGE_COUNT (FLASH_IMAGE_SIZE / FLASH_PAGE_SIZE)
#define FLASH_PAGES_PER_BLOCK 16
#define FLASH_BLOCK_SIZE (FLASH_PAGE_SIZE * FLASH_PAGES_PER_BLOCK)
#define FLASH_BLOCK_COUNT (FLASH_IMAGE_SIZE / FLASH_BLOCK_SIZE)

/**
 * @brief  Reads one full page into a given buffer of atleast FLASH_PAGE_SIZE size
 * 
 * The function accepts the file descriptor of the flash image, the page number 
 * and the buffer and reads the bytes of a page into the buffer
 * 
 * @param[in] fd File descriptor of the flash image
 * @param[in] page_number Page number to be read from the flash
 * @param[out] buffer Pointer to the buffer where the read bytes will be stored
 * 
 * @return 0 on success, or -1 if an errorr occurs and errno is set
 * 
 * @note Caller is responsible for closing the file descriptor with close()
 */
int flash_read_page (int fd, size_t page_number, unsigned char* buffer);

/**
 * @brief  Writes one full page into the flash
 * 
 * The function accepts the file descriptor of the flash image, the page number 
 * and the buffer and writes teh contents of the buffer into the page number section
 * of the flash image
 * 
 * @param[in] fd File descriptor of the flash image
 * @param[in] page_number Page number to be read from the flash
 * @param[in] buffer Pointer to the buffer containing the write data
 * 
 * @return 0 on success, or -1 if an errorr occurs and errno is set
 * 
 * @note Caller is responsible for closing the file descriptor with close()
 */
int flash_program_page (int fd, size_t page_number, const unsigned char* buffer);

/**
 * @brief  Erases one Eraseblock from the flash drive
 * 
 * The function accepts the file descriptor of the flash image, 
 * block number and erases all pages within that block by setting all the bits 
 * in all pages to 1
 * 
 * @param[in] fd File descriptor of the flash image
 * @param[in] block_number Page number to be read from the flash
 * 
 * @return 0 on success, or -1 if an errorr occurs and errno is set
 * 
 * @note Caller is responsible for closing the file descriptor with close()
 */
int flash_erase_block (int fd, size_t block_number);

int flash_format(int fd);
int flash_validate_image(int fd);
#endif
