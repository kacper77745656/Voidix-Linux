/* Stands in for the compositor's tidying: removes the given directory (an app's control group) again and again; it only
   succeeds while the group is empty, like the compositor's rmdir of a group whose app has ended. Ends after SECONDS. */
#include <stdlib.h>
#include <time.h>
#include <unistd.h>
int main(int argc, char **argv)
{
	if (argc < 3) return 2;
	time_t end = time(NULL) + atoi(argv[2]);
	while (time(NULL) < end) { rmdir(argv[1]); usleep(300); }
	return 0;
}
