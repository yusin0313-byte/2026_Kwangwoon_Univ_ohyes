#define _DEFAULT_SOURCE /*DT_REG를 감싼 dirent.h의 __USE_MISC 매크로를 활성화:gemini*/
#include "context_monitor.h"

#define POLICY_PATH "/home/user/CAAFS/json_folder"
#define MAX_POLICIES 64 /*임시 value*/
#define MAX_PATH_LENGTH 256 /*임시 value*/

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
    FILE* tmp_fp = NULL;
    /*read all the files in POLICY_PATH*/
    while((dent = readdir(POLICY_DIR)) !=NULL)
    {
        /*자기 자신, 부모 폴더 스킵*/
        if (strcmp(dent->d_name, ".") == 0 || strcmp(dent->d_name, "..") == 0) continue;   
        if((dent->d_type) =! DT_REG) /*파일이 아니라면*/
        {
            continue;
        }
        printf("[MONITOR] init: read file %s\n",dent->d_name);

        /*========parsing json========*/
        /*make some path*/
        char temp_path[MAX_PATH_LENGTH]= {'\0',};
        snprintf(temp_path,sizeof(temp_path),"%s/%s",POLICY_PATH,dent->d_name);/*하드코딩 주의*/
        fprintf(stdout,"%s/%s\n",POLICY_PATH,dent->d_name);/*하드코딩 주의*/
        
        tmp_fp = fopen(temp_path,"r");
        if(tmp_fp == NULL){ printf("[MONITOR] init: fopen %s failed.\n",temp_path); return 1;}
        
        /*get size for making a buffer*/
        if(fseek(tmp_fp,0,SEEK_END)){fprintf(stderr,"[MONITOR] init: fseek failed.\n"); return 1;}
        long size = ftell(tmp_fp);
        rewind(tmp_fp);

        fprintf(stdout,"%ld\n",size);
        
        /* read the whole content of json file*/
        char* buff_json = malloc(size+1);
        fread(buff_json,size,1,tmp_fp);
        buff_json[size]='\0';
        fclose(tmp_fp);
        
        /*parsing*/
        cJSON* json_root = cJSON_Parse(buff_json);
        free(buff_json);

        if(json_root == NULL)
        {
            printf("[MONITOR]JSON_ROOT Parsing Failed.\n");
            return 1;
        }

        /*read elements*/
        cJSON* condi = cJSON_GetObjectItem(json_root,"conditions");
        cJSON* rules = cJSON_GetObjectItem(condi,"rules");
        cJSON* rule0 = cJSON_GetArrayItem(rules,0);
        cJSON* end = cJSON_GetObjectItem(rule0,"end");
        if(cJSON_IsString(end))
        {
            fprintf(stdout,"end time : %s\n",end->valuestring);

        }

        /*free cJSON*/
        cJSON_Delete(json_root);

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