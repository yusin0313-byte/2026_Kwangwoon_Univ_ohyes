1. (퓨즈 설치 안되어있으면)
   sudo apt update
   
   sudo apt install libfuse3-dev

2. nano myfs.c 하고 first_fuse_test.c 코드 복붙

3. 원본 폴더랑 파일 준비

mkdir -p /tmp/fuse_root_a

mkdir -p /tmp/fuse_root_b

mkdir -p /tmp/mnt

echo "hello A" > /tmp/fuse_root_a/a.txt

echo "hello B" > /tmp/fuse_root_b/b.txt

4. 실행 ./myfs /tmp/mnt -f

5. 파일 탐색기나 ls /tmp/mnt로 확인하면 10초마다 보이는 파일 바뀜

6. 로깅은 /tmp/fuse_log.txt 에서 확인 가능

sudo fusermount3 -u /tmp/mnt

gcc myfs.c -o myfs -lfuse3 -lpthread
