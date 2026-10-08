#define _GNU_SOURCE
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/prctl.h>
#include <unistd.h>

int main(int argc, char **argv)
{
    if (argc < 2) {
        fprintf(stderr, "usage: %s PROGRAM [ARG ...]\n", argv[0]);
        return 2;
    }

    if (prctl(PR_SET_PTRACER, PR_SET_PTRACER_ANY, 0, 0, 0) != 0) {
        fprintf(stderr, "PR_SET_PTRACER failed: %s\n", strerror(errno));
        return 3;
    }

    execvp(argv[1], &argv[1]);
    fprintf(stderr, "execvp failed: %s\n", strerror(errno));
    return 4;
}
