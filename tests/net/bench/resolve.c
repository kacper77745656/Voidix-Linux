/* Test helper: look a name up the way every program does (glibc
   getaddrinfo), and print the addresses. */
#include <arpa/inet.h>
#include <netdb.h>
#include <stdio.h>

int main(int argc, char **argv)
{
	struct addrinfo hints = { .ai_socktype = SOCK_STREAM }, *res, *ai;
	if (argc != 2) return 2;
	int r = getaddrinfo(argv[1], NULL, &hints, &res);
	if (r) { printf("error: %s\n", gai_strerror(r)); return 1; }
	for (ai = res; ai; ai = ai->ai_next) {
		char b[64];
		void *a = ai->ai_family == AF_INET ? (void *)&((struct sockaddr_in *)ai->ai_addr)->sin_addr
						   : (void *)&((struct sockaddr_in6 *)ai->ai_addr)->sin6_addr;
		printf("%s\n", inet_ntop(ai->ai_family, a, b, sizeof b));
	}
	freeaddrinfo(res);
	return 0;
}
