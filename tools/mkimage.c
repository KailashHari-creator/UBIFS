#include "../include/flash.h"

#include <errno.h>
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
    int userfile = open(filename, O_WRONLY|O_CREAT|O_EXCL, 0600);
    if (userfile != -1)
    {
        unsigned char buffer[FLASH_PAGE_SIZE];
        memset(&buffer, 0xFF, sizeof(buffer));
        for (int i=0; i<FLASH_PAGE_COUNT; i++)
        {
            size_t progress = 0;
            while (progress < sizeof(buffer))
            {
                ssize_t result = write(userfile, buffer+progress, sizeof(buffer)-progress);
                if (result > 0)
                    progress+=result;
                else if (result == -1 && errno == EINTR)
                {
                    continue;
                }
                else if (result == 0)
                {
                    printf("Error: No bytes written");
                    close(userfile);
                    return 5;
                }
                else
                {
                    perror("Failed to write into file");
                    close(userfile);
                    return 4;
                }
            }
        }
        if (fsync(userfile) < 0)
        {
            perror("Error syncing file");
            close(userfile);
            return 6;
        }
        if(close(userfile))
        {
            perror("Invalid close of file");
            return 3;
        }
        printf("Successfully wrote %s \n", filename);
    }
    else
    {
        perror("Error opening the file");
        return 2;
    }
    return 0;
}