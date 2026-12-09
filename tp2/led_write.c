#include <stdio.h>
#include <fcntl.h>
#include <unistd.h>

int main(void)
{
	    int fd = open("/sys/class/leds/hps_led0/brightness", O_WRONLY);
	        if (fd < 0) {
			        perror("open");
				        return 1;
					    }

		    while (1) {
			            lseek(fd, 0, SEEK_SET);
				            write(fd, "1", 1);
					            usleep(500000);          /* 0,5 s */

						            lseek(fd, 0, SEEK_SET);
							            write(fd, "0", 1);
								            usleep(500000);
									        }

		        close(fd);
			    return 0;
}
