"""Exercise the real TF-export function with fake flash, DMA allocation and filesystem."""
from pathlib import Path
import os,re,subprocess,tempfile
ROOT=Path(__file__).resolve().parents[1]

def function(source,name):
    m=re.search(r'\b'+name+r'\s*\([^;]*?\)\s*\{',source,re.S); assert m
    d=1
    for i in range(m.end(),len(source)):
        d+=(source[i]=='{')-(source[i]=='}')
        if d==0:return source[m.start():i+1]
    raise AssertionError(name)

def test_export_dma_lifecycle():
    override=os.environ.get('NES_TEST_OLD_EXPORT')
    src=Path(override).read_text() if override else (ROOT/'main'/'pet_p4_raw_assets.c').read_text()
    fn=function(src,'pet_p4_raw_assets_export_to_tf')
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
#define PET_P4_RAW_SLOT_COUNT 2
#define PET_P4_RAW_HEADER_BYTES 4096U
#define PET_P4_RAW_PACK_ID_BYTES 64U
#define PET_P4_TF_IO_CHUNK 32768U
#define PET_P4_TF_DIR "test"
#define PET_P4_TF_APP_DIR "test/app"
#define MALLOC_CAP_INTERNAL 1
#define MALLOC_CAP_DMA 2
#define ESP_OK 0
static unsigned char flash[50000], sink[50000];
static int cap, allocs, frees, opens, closes, unlinks, fail_write; static size_t sent;
typedef struct {unsigned size;} esp_partition_t;
static esp_partition_t part={sizeof(flash)};
static bool pet_p4_sd_mounted(void){return true;}
static bool pack_id_is_valid(const char *p){return strlen(p)==64;}
static const esp_partition_t *raw_partition_for_slot(int i){(void)i;return &part;}
static bool load_cache(int i){(void)i;return true;}
static int esp_partition_read(const esp_partition_t *p,size_t off,void *buf,size_t n){(void)p;memcpy(buf,flash+off,n);return 0;}
static uint32_t get_u32(const unsigned char *p){uint32_t x;memcpy(&x,p,4);return x;}
static void set_error(char *p,size_t n,const char *s){snprintf(p,n,"%s",s);}
static void tf_record(bool ok,const char *msg){(void)ok;(void)msg;}
static void tf_path_for(const char *id,char *out,size_t n){(void)id;snprintf(out,n,"game.bin");}
static void *heap_caps_malloc(size_t n,int caps){assert(caps==(MALLOC_CAP_INTERNAL|MALLOC_CAP_DMA));if(n>(size_t)cap)return NULL;allocs++;return malloc(n);}
static void heap_caps_free(void *p){frees++;free(p);}
static int fake_mkdir(const char *p,int mode){(void)p;(void)mode;return 0;}
static FILE *fake_open(const char *p,const char *m){(void)p;(void)m;opens++;return (FILE*)1;}
static size_t fake_write(const void *p,size_t a,size_t n,FILE*f){(void)f;if(fail_write)return 0;memcpy(sink+sent,p,a*n);sent+=a*n;return n;}
static int fake_close(FILE*f){(void)f;closes++;return 0;}
static int fake_unlink(const char*p){(void)p;unlinks++;return 0;}
static void vTaskDelay(int n){(void)n;}
#define mkdir fake_mkdir
#define fopen fake_open
#define fwrite fake_write
#define fclose fake_close
#define unlink fake_unlink
'''
    test=r'''
int main(void){
 char id[65],error[160];memset(id,'a',64);id[64]=0;memcpy(flash+24,id,65);
 uint32_t size=45000;memcpy(flash+16,&size,4);
 for(unsigned i=4096;i<size;i++)flash[i]=(unsigned char)i;
 cap=0;assert(!pet_p4_raw_assets_export_to_tf(0,id,error,sizeof(error)));assert(opens==0&&allocs==0);
 cap=8192;assert(pet_p4_raw_assets_export_to_tf(0,id,error,sizeof(error)));
 assert(allocs==1&&frees==1&&opens==1&&closes==1&&sent==size&&!memcmp(sink,flash,size));
 fail_write=1;sent=0;assert(!pet_p4_raw_assets_export_to_tf(0,id,error,sizeof(error)));
 assert(allocs==2&&frees==2&&opens==2&&closes==2&&unlinks==1);
 return 0;
}
'''
    with tempfile.TemporaryDirectory() as d:
        c=Path(d)/'test.c';exe=Path(d)/'test';c.write_text(pre+helper+'bool '+fn+'\n'+test)
        subprocess.run(['cc','-std=c11',str(c),'-o',str(exe)],check=True)
        subprocess.run([str(exe)],check=True)
if __name__=='__main__':test_export_dma_lifecycle()
