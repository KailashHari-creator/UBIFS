#include "../include/flash.h"
#include <fcntl.h>
#include <stdio.h>
#include <unistd.h>

int main (int argc, char* argv[])
{
    if (argc != 2)
    {
        printf("Usage : %s <filename> \n", argv[0]);
        return 1;
    }
    char* filename = argv[1];
    int userfile = open(filename, O_RDONLY, 0600);
    if (userfile != -1)
    {
        unsigned char buffer[FLASH_PAGE_SIZE];
        if(flash_read_page(userfile, 0, buffer) == -1)
        {
            perror("Error");
            return 2;
        }
        for (int i=0; i<31; i++)
        {
            printf("%02x  ",buffer[i]);
        }
        printf("\n");
        if(close(userfile))
        {
            perror("Invalid close of file");
            return 3;
        }
        printf("Successfully read from %s \n", filename);
    }
    else
    {
        perror("Failed to open file");
        return 1;
    }
    return 0;
}