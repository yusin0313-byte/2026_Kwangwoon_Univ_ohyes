#include "context_monitor.h"

#define POLICY_PATH "/home/user/CAAFS/json_folder"
#define MAX_POLICIES 64


policy policies[MAX_POLICIES]={'\0',};

int init()
{
    memset(policies,0,sizeof(policies));
    
}

int main()
{
    printf("testing\n");
    return 0;

}