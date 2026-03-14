#include "context_monitor.h"





int main()
{
    char sock_path[MAX_PATH_LENGTH] = {'\0',};
    char* cwd = getcwd(NULL,0); /*동적 할당*/
    dirname(cwd);
    // dirname(cwd);
    strcat(sock_path,cwd);
    strcat(sock_path,"/sock");
    strcat(sock_path,"/");
    strcat(sock_path,"example_sock.sock");

    char* sample_string = strdup(cwd);

    int sock_fd = socket(AF_UNIX,SOCK_DGRAM, 0);

    struct sockaddr_un addr = { .sun_family = AF_UNIX};
    strcpy(addr.sun_path,sock_path);
    
    fprintf(stdout,"sending message :: %s\n",sample_string);
    sendto(sock_fd,sample_string,strlen(sample_string)+1,NULL,(struct sockaddr*)&addr,sizeof(addr));
    

    close(sock_fd);
    free(sample_string);    
    free(cwd);
}