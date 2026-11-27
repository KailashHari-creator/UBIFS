#include "../include/flash.h"
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

int main (int argc, char* argv[])
{
    if (argc != 2)
    {
        printf("Usage : %s <filename> \n", argv[0]);
        return 1;
    }
    char* filename = argv[1];
    int userfile = open(filename, O_RDWR);
    if (userfile != -1)
    {
        unsigned char source_buffer[FLASH_PAGE_SIZE];
        unsigned char readback_buffer[FLASH_PAGE_SIZE];
        memset(source_buffer, 'A', sizeof(source_buffer));
        if(flash_program_page(userfile, 0, source_buffer) == -1)
        {
            perror("Error");
            close(userfile);
            return -1;
        }
        if (fsync(userfile) < 0)
        {
            perror("Error syncing file");
            close(userfile);
            return -1;
        }
        if(flash_read_page(userfile, 0, readback_buffer) == -1)
        {
            perror("Readback failed");
            close(userfile);
            return -1;
        }
        if(memcmp(source_buffer, readback_buffer, FLASH_PAGE_SIZE))
        {
            fprintf(stderr,"Readback data mismatch");
            close(userfile);
            return -1;
        }
        if(close(userfile))
        {
            perror("Invalid close of file");
            return 3;
        }
    }
    else
    {
        perror("Failed to open file");
        return 1;
    }
    return 0;
}