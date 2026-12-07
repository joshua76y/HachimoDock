"""Exercise staged TF commit with real production code and fake IO."""
from pathlib import Path
import os,re,subprocess,tempfile
ROOT=Path(__file__).resolve().parents[1]
def function(source,name):
    m=re.search(r'\b'+name+r'\s*\([^;]*?\)\s*\{',source,re.S); assert m,name
    d=1
    for i in range(m.end(),len(source)):
        d+=(source[i]=='{')-(source[i]=='}')
        if d==0:return source[m.start():i+1]
    raise AssertionError(name)

def test_commit_dma_lifecycle_and_failure_safety():
    override=os.environ.get('NES_TEST_OLD_EXPORT');src=Path(override).read_text() if override else (ROOT/'main'/'pet_p4_raw_assets.c').read_text()
    fn=function(src,'pet_p4_raw_assets_tf_write_commit')
    try: helper='static unsigned char *'+function(src,'tf_dma_buffer_alloc')+'\n'
    except AssertionError: helper=''
    pre=r'''
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#define PET_P4_TF_IO_CHUNK 32768U
#define MALLOC_CAP_INTERNAL 1
#define MALLOC_CAP_DMA 2
static unsigned char *g_tf_write_data; static unsigned g_tf_write_total,g_tf_write_received,g_tf_write_next_index,g_tf_write_last_len;
static unsigned long long g_tf_write_checksum; static bool g_tf_write_active,g_tf_active; static char g_tf_pack[65],g_tf_write_pack[65],g_tf_write_tmp[32],g_tf_write_final[32],g_tf_write_manifest[64];
static unsigned char expected[50000],sink[50000]; static size_t sent;static int cap,allocs,frees,opens,closes,unlinks,renames,closed_active,fail_write;
static void set_error(char*p,size_t n,const char*s){snprintf(p,n,"%s",s);}
static void tf_record(bool ok,const char *msg){(void)ok;(void)msg;}
static void pet_p4_raw_assets_tf_write_abort(void){free(g_tf_write_data);g_tf_write_data=NULL;g_tf_write_active=false;}
static void pet_p4_raw_assets_close_tf(void){closed_active++;g_tf_active=false;}
static bool pet_p4_raw_assets_tf_manifest_path(const char*a,char*b,size_t n){(void)a;(void)b;(void)n;return false;}
static bool pet_p4_raw_assets_tf_manifest_write(const char*a,const char*b){(void)a;(void)b;return true;}
static void *heap_caps_malloc(size_t n,int caps){assert(caps==(MALLOC_CAP_INTERNAL|MALLOC_CAP_DMA));if(n>(size_t)cap)return NULL;allocs++;return malloc(n);}
static void heap_caps_free(void *p){frees++;free(p);}
static FILE *fake_open(const char*p,const char*m){(void)p;(void)m;opens++;return (FILE*)1;}
static size_t fake_write(const void*p,size_t a,size_t n,FILE*f){(void)f;if(fail_write)return 0;memcpy(sink+sent,p,a*n);sent+=a*n;return n;}
static int fake_close(FILE*f){(void)f;closes++;return 0;}
static int fake_unlink(const char*p){(void)p;unlinks++;return 0;}
static int fake_rename(const char*a,const char*b){(void)a;(void)b;renames++;return 0;}
static void vTaskDelay(int n){(void)n;}
#define fopen fake_open
#define fwrite fake_write
#define fclose fake_close
#define unlink fake_unlink
#define rename fake_rename
'''
    post=r'''
static void stage(void){g_tf_write_total=45000;g_tf_write_received=45000;g_tf_write_checksum=5;g_tf_write_data=malloc(45000);memcpy(g_tf_write_data,expected,45000);g_tf_write_active=true;strcpy(g_tf_write_pack,"new");strcpy(g_tf_pack,"current");g_tf_active=true;strcpy(g_tf_write_tmp,"tmp");strcpy(g_tf_write_final,"final");}
int main(void){char e[128];for(int i=0;i<45000;i++)expected[i]=(unsigned char)i;
 stage();cap=0;assert(!pet_p4_raw_assets_tf_write_commit(45000,5,e,sizeof(e)));assert(opens==0&&g_tf_write_active&&g_tf_write_data&&closed_active==0);
 cap=8192;assert(pet_p4_raw_assets_tf_write_commit(45000,5,e,sizeof(e)));assert(allocs==1&&frees==1&&sent==45000&&!memcmp(sink,expected,45000)&&renames==1&&closed_active==0);
 sent=0;fail_write=1;stage();assert(!pet_p4_raw_assets_tf_write_commit(45000,5,e,sizeof(e)));assert(allocs==2&&frees==2&&unlinks>=1&&renames==1&&closed_active==0);
 return 0;}
'''
    with tempfile.TemporaryDirectory() as d:
        c=Path(d)/'test.c';exe=Path(d)/'test';c.write_text(pre+helper+'bool '+fn+'\n'+post)
        subprocess.run(['cc','-std=c11',str(c),'-o',str(exe)],check=True)
        subprocess.run([str(exe)],check=True)
if __name__=='__main__':test_commit_dma_lifecycle_and_failure_safety()
