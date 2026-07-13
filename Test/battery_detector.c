#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <time.h>
#include <sys/stat.h>

#define OUTPUT_FILE "/tmp/context/battery_state.txt"

int main()
{
    FILE *fp;

    /* 랜덤 시드 초기화 */
    srand(time(NULL));

    /* 디렉토리 생성 */
    mkdir("/tmp/context", 0777);

    while (1) {
        int battery = rand() % 101;  // 0~100

        fp = fopen(OUTPUT_FILE, "w");
        if (fp == NULL) {
            perror("[DETECTOR] fopen");
            sleep(2);
            continue;
        }

        fprintf(fp, "%d\n", battery);
        fclose(fp);

        printf("[DETECTOR] battery=%d%%\n", battery);

        sleep(2);  // 2초마다 갱신
    }

    return 0;
}
