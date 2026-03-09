#define _DEFAULT_SOURCE /*DT_REG를 감싼 dirent.h의 __USE_MISC 매크로를 활성화:gemini*/
#include "context_monitor.h"

#define POLICY_PATH "/home/user/CAAFS/json_folder"
#define MAX_POLICIES 64 /*임시 value*/


policy policies[MAX_POLICIES]={'\0',};

/*it might be reused when the policies are newly updated.*/
DIR* POLICY_DIR=NULL;

/*init the policy array & read all policies' json from POLICY_PATH*/
int monitor_init()
{
    memset(policies,0,sizeof(policies)); /*init the 정책배열*/
    
    /*=======reading policies=======*/
    /*open dir to read the policy files list*/
    POLICY_DIR = opendir(POLICY_PATH);
    if(POLICY_DIR == NULL){printf("[MONITOR] opendir failed.\n"); return 1;}

    struct dirent* dent;

    /*read all the files in POLICY_PATH*/
    while((dent = readdir(POLICY_DIR)) !=NULL)
    {
        if(dent->d_type == DT_REG) /*파일이라면*/
        {
            printf("[MONITOR] init: read file %s\n",dent->d_name);
        }
    }


    return 0;
}

/*end of the contxt_monitor*/
void monitor_destroy()
{
    printf("[MONITOR] Ended.\n");
    return;
};

int main()
{
    if(monitor_init() == 1) return 1;
    
    printf("testing\n");
    return 0;

}