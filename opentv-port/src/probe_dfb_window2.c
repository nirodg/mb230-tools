#define _GNU_SOURCE
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <stdint.h>

typedef int DFBResult;
typedef DFBResult (*DFBInitFn)(int *argc, char **argv[]);
typedef DFBResult (*DFBCreateFn)(void **interface);
typedef const char* (*DFBErrorStringFn)(DFBResult result);
typedef DFBResult (*GetLayerFn)(void*, unsigned int, void**);
typedef DFBResult (*CreateWindowFn)(void*, void*, void**);
typedef DFBResult (*LayerSetCoopFn)(void*, int);

static DFBErrorStringFn pErr;
static const char *E(DFBResult r){ return pErr?pErr(r):"?"; }

int main(void){
    setenv("DFBARGS","system=fbdev,wm=sawman,no-cursor,no-sighandler,module-dir=/vendor/lib/dfb/directfb-1.7-1",0);
    void *lib=dlopen("/vendor/lib/dfb/libdirectfb-1.7.so.1",RTLD_NOW|RTLD_GLOBAL);
    if(!lib){ printf("dlopen %s\n", dlerror()); return 2; }
    DFBInitFn pInit=dlsym(lib,"DirectFBInit");
    DFBCreateFn pCreate=dlsym(lib,"DirectFBCreate");
    pErr=dlsym(lib,"DirectFBErrorString");
    int ac=1; char *avv[]={"probe",NULL}; char **av=avv;
    DFBResult r=pInit(&ac,&av); printf("init=%d\n",r);
    void *dfb=NULL; r=pCreate(&dfb); printf("create=%d dfb=%p\n",r,dfb);
    if(r||!dfb) return 1;
    GetLayerFn getLayer=(GetLayerFn)(((unsigned long*)dfb)[14]);
    void *layer=NULL; r=getLayer(dfb,0,&layer);
    printf("layer=%p r=%d\n",layer,r);
    if(r||!layer) return 1;
    unsigned long *lv=(unsigned long*)layer;
    LayerSetCoopFn setCoop=(LayerSetCoopFn)lv[11];
    CreateWindowFn createWindow=(CreateWindowFn)lv[33];
    printf("setCoop=%p createWindow=%p\n",(void*)setCoop,(void*)createWindow);

    /* try shared coop explicitly */
    if(setCoop){ r=setCoop(layer,1); printf("coop(shared)=%d %s\n",r,E(r)); }

    /* guess A: DirectFB 1.7 style - flags,caps,posx,posy,width,height,pixelformat,surface_caps,stacking,options,... */
    {
        uint32_t d[64]; memset(d,0,sizeof(d));
        /* DWDESC_POSX=1,POSY=2,WIDTH=4,HEIGHT=8,CAPS=0x10,SURFACE_CAPS=0x20,PIXELFORMAT=0x40 common in 1.4+ */
        d[0]=0x1f; /* flags pos/size/caps */
        d[1]=0x00000001; /* caps DWCAPS_ALPHACHANNEL? or NONE */
        d[2]=80; d[3]=80; d[4]=400; d[5]=250; /* pos,size */
        void *win=NULL; r=createWindow(layer,d,&win);
        printf("A flags=0x%x caps=0x%x -> %d %s win=%p\n",d[0],d[1],r,E(r),win);
    }
    {
        uint32_t d[64]; memset(d,0,sizeof(d));
        d[0]=0x0000000f; d[2]=80; d[3]=80; d[4]=400; d[5]=250;
        void *win=NULL; r=createWindow(layer,d,&win);
        printf("B flags=0x%x -> %d %s win=%p\n",d[0],r,E(r),win);
    }
    {
        /* try DWDESC_WIDTH|HEIGHT|POSX|POSY = 1|2|4|8 in different order of fields? maybe flags,width,height,posx,posy */
        uint32_t d[64]; memset(d,0,sizeof(d));
        d[0]=0x0f; d[1]=400; d[2]=250; d[3]=80; d[4]=80;
        void *win=NULL; r=createWindow(layer,d,&win);
        printf("C -> %d %s win=%p\n",r,E(r),win);
    }
    {
        /* with surface caps ARGB */
        uint32_t d[64]; memset(d,0,sizeof(d));
        d[0]=0x3f; /* pos,size,caps,surface_caps */
        d[1]=0x00000001; /* DWCAPS_ALPHACHANNEL */
        d[2]=80; d[3]=80; d[4]=400; d[5]=250;
        d[7]=0x00000001; /* DSCAPS_PREMULTIPLIED? or PRIMARY */
        void *win=NULL; r=createWindow(layer,d,&win);
        printf("D -> %d %s win=%p\n",r,E(r),win);
    }

    printf("done\n");
    return 0;
}
