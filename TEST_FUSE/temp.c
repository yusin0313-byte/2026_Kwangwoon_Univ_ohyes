#define FUSE_USE_VERSION 31

#include <stdio.h>

#include <fuse.h>

#include <string.h>
#include <errno.h>
#include <time.h>
#include <unistd.h>
#include <stdlib.h>//getcwd 현재 절대 경로 얻기
//따로 헤더 only file  만들어두기
time_t FSstart_time;
time_t now; //for temporary time

//fs구성 시 필요한 순서대로 작성함.
struct temp 
{
		const char* fileName;
}mytemp;

void prt(void)//logging function
{
	now = time(NULL);
	
	if (now == (time_t)-1) 
	{			// time() 실패는 흔치 않지만, 오류를 고려하면 안전합니다.
        	perror("time");
        	return;
    	}
	
	struct tm tm_local;
	if (localtime_r(&now, &tm_local) == NULL) 
	{
        	// 변환 실패 시 NULL 반환
        	perror("localtime_r");
        	return 1;
    	}
	char buf[64];
    	if (strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M:%S", &tm_local) == 0) 
	{
        	// buf가 너무 작거나 기타 이유로 실패할 수 있음
        	fprintf(stderr, "strftime failed (buffer too small or invalid format)\n");
        	return;
    	}

	printf("\n=====================================\t");
	puts(buf);
	printf("\n");
	return;
}

/*보이기만 하는 fs(dir & file Exist.)*/
static int getattr_handler(const char* path, struct stat* st,struct fuse_file_info *fi)
{
	prt();
	//속성 반환 함수
	memset(st,0,sizeof(struct stat));
	printf("getattr_handler called.\n");
	printf("getattr_handler's path: %s\n",path);
	if(strcmp(path,"/")==0)
	{
		st->st_mode = S_IFDIR | 0755;
		st->st_nlink=2;
	}
	else if(strcmp(path+1,"myFuseExample")==0)
	{
		st->st_mode= S_IFREG | 0444;
		st->st_nlink = 1;
		st->st_size = 30;//여기에 적힌 만큼 read요청을 보냄,0이면 cat안할 수도 있음
		//st->ino
		st->st_uid = 999;
		st->st_gid = 99;
		//st->atime
		//st->ctime
		//st->mtime
	}
	else
	{
		return -ENOENT;
	}
	return 0;
}

static int readdir_handler(const char* path, void* buf, fuse_fill_dir_t filler, off_t offset, struct fuse_file_info* fi, enum fuse_readdir_flags flags)
{
	prt();
	printf("readdir_handler called.\n");
	printf("readdir_handler's path: %s\n",path);
	//디렉토리 목록 반환 함수
	(void)offset;
	(void)fi;
	(void)flags;

	if(strcmp(path,"/")!=0)
	{
		return -ENOENT;
	}

		//보여주고 싶은 것들 
	filler(buf,".",NULL,0,0); 	// root는 특수해서 일부 정보는 알아서 채워져있음
	filler(buf,"..",NULL,0,0); 	// root보다 상위의 폴더는 리눅스 fs 로 expr
	filler(buf,mytemp.fileName,NULL,0,0);		//myFuseExample 로 나타남
	filler(buf,"test a readdir_handler",NULL,0,0);	//그냥 문자열 주면 '내용'으로 나타남

	return 0;
}

/*읽기 가능한 fs*/

static int open_handler(const char* path, struct fuse_file_info* fi)
{//성공 시 0, 실패 시 -errno 반환

	//logging
	prt();
	printf("open_handler called.\n");
	printf("open_handler's path: %s\n",path);
	//디렉토리 목록 반환 함수

	//경로 얻기


	//존재 유무 판단, 권한 체크
	(void*) fi;

	if(strcmp(path,"/") ==0)
	{
		return 0;
	}
	else if(strcmp(path+1,mytemp.fileName)==0)
	{
		return 0;
	}
	else
	{
		return -ENOENT;	//파일이나 디렉토리가 없음을 알리는 에러코드
	}

	//fi->flags에 권한 저장
	


	//fi->fh 에 path 같은 것 저장
}

static int read_handler(const char* path, char* buf, size_t size, off_t offset,struct fuse_file_info *fi)
{
	//logging
	prt();
	printf("read_handler called.\n");
	printf("read_handler's path: %s\n",path);
	
	//권한 체크

	//read가 가능한지 체크

	//경로 처리?

	char* test = "read_handler_testString.";
	
	memcpy(buf,test+offset,strlen(test+1));//test+offset이 존재하는지 체크해야함
	//memcpy(buf,test,5);
	memcpy(buf,"HH",1);//memcpy가 덮어쓰기라는 사실 show용

	//임의 숫자 for test
	return strlen(test+1);
}

/*Writable FS*/

static int create_handler(const char* path, mode_t mode, struct fuse_file_info* fi)
{
	//check the path: existence or auth
	//parent dir doesnt exist
	//already exist
	if(strcmp(path,"/") ==0)
	{
		return -EEXIST;
	}
	else if(strcmp(path+1,mytemp.fileName)==0)
	{
		return -EEXIST;
	}
	mode = 0755;	
	return 0;
}

static int write_handler(const char*,const char*,size_t,off_t,struct fuse_file_info* fi)
{
}

static int truncate_handler(const char*, off_t, struct fuse_file_info *fi)
{
}

static int unlink_handler(const char*)
{
}

static int mkdir_handler(const char*,mode_t)
{
}

static int rmdir_handler(const char*)
{
}

	//fs시작 시 호출되는 함수
static void *init_handler(struct fuse_conn_info* conn, struct fuse_config *cfg)
{
	FSstart_time = time(NULL);
	prt();
	printf("myFS started.\n");
	mytemp.fileName = strdup("myFuseExample");//테스트용 
	return NULL;
}
	//fs종료 시 호출되는 함수, 프로세스 강제 종료 시 호출되지 않을 수 있다.
static void destroy_handler(void* private_data)
{
	prt();
	printf("myFS ended.\n");
	return NULL;
}

//내 파일 시스템에서 사용할 open/read/... 함수들 지정
static const struct fuse_operations myFUSE_example_ops =
{
	.init		= init_handler,
	.getattr 	= getattr_handler,
	.readdir 	= readdir_handler,
	.open 		= open_handler,
	.read 		= read_handler ,
	.create 	= create_handler ,

	.destroy 	= destroy_handler
};


int main(int argc, char* argv[])
{
	return fuse_main(argc,argv,&myFUSE_example_ops,0);
}





































