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
typedef DFBResult (*ReleaseFn)(void*);
typedef DFBResult (*GetSurfaceFn)(void*, void**);
typedef DFBResult (*RaiseFn)(void*);
typedef DFBResult (*SurfSetColorFn)(void*, uint8_t, uint8_t, uint8_t, uint8_t);
typedef DFBResult (*SurfFillRectFn)(void*, int, int, int, int);
typedef DFBResult (*SurfFlipFn)(void*, void*, unsigned int);

static DFBErrorStringFn pErr;
static const char *E(DFBResult r){ return pErr?pErr(r):"?"; }

int main(int argc,char**argv){
    int step=(argc>1)?atoi(argv[1]):1; /* 1=create only,2=+surface,3=+raise,4=+draw+flip */
    unsigned int lid=(argc>2)?(unsigned int)atoi(argv[2]):0;
    int hold=(argc>3)?atoi(argv[3]):3;
    setenv("DFBARGS","system=fbdev,wm=sawman,no-cursor,no-sighandler,module-dir=/vendor/lib/dfb/directfb-1.7-1",0);
    void *lib=dlopen("/vendor/lib/dfb/libdirectfb-1.7.so.1",RTLD_NOW|RTLD_GLOBAL);
    if(!lib){ printf("dlopen %s\n", dlerror()); return 2; }
    DFBInitFn pInit=dlsym(lib,"DirectFBInit");
    DFBCreateFn pCreate=dlsym(lib,"DirectFBCreate");
    pErr=dlsym(lib,"DirectFBErrorString");
    int ac=1; char *avv[]={"probe",NULL}; char **av=avv;
    pInit(&ac,&av);
    void *dfb=NULL; DFBResult r=pCreate(&dfb);
    if(r||!dfb){ printf("create dfb fail %d\n",r); return 1; }
    GetLayerFn getLayer=(GetLayerFn)(((unsigned long*)dfb)[14]);
    void *layer=NULL; r=getLayer(dfb,lid,&layer);
    printf("layer%u=%p r=%d %s\n",lid,layer,r,E(r));
    if(r||!layer) return 1;
    unsigned long *lv=(unsigned long*)layer;
    CreateWindowFn createWindow=(CreateWindowFn)lv[33];
    uint32_t d[64]; memset(d,0,sizeof(d));
    d[0]=0x0f; d[2]=100; d[3]=100; d[4]=400; d[5]=200;
    void *win=NULL; r=createWindow(layer,d,&win);
    printf("step%d CreateWindow=%d %s win=%p\n",step,r,E(r),win);
    if(r||!win) goto out;
    unsigned long *wv=(unsigned long*)win;
    void *surf=NULL;
    if(step>=2){
        GetSurfaceFn getSurf=(GetSurfaceFn)wv[10];
        r=getSurf?getSurf(win,&surf):-1;
        printf("GetSurface=%d %s surf=%p\n",r,E(r),surf);
    }
    if(step>=3 && win){
        RaiseFn raiseToTop=(RaiseFn)wv[33];
        if(raiseToTop){ r=raiseToTop(win); printf("RaiseToTop=%d %s\n",r,E(r)); }
    }
    if(step>=4 && surf){
        unsigned long *sv=(unsigned long*)surf;
        SurfSetColorFn setColor=(SurfSetColorFn)sv[26];
        SurfFillRectFn fillRect=(SurfFillRectFn)sv[42];
        SurfFlipFn flipFn=(SurfFlipFn)sv[20];
        if(setColor) setColor(surf,0,200,0,200);
        if(fillRect) fillRect(surf,10,10,200,60);
        if(flipFn){ r=flipFn(surf,NULL,0); printf("Flip=%d %s\n",r,E(r)); }
    }
    printf("holding %ds\n", hold); fflush(stdout); sleep(hold);
    if(surf){ ReleaseFn rel=(ReleaseFn)((unsigned long*)surf)[4]; if(rel){ r=rel(surf); printf("surf release=%d\n",r); } }
    if(win){ ReleaseFn rel=(ReleaseFn)wv[4]; if(rel){ r=rel(win); printf("win release=%d\n",r); } }
    printf("clean exit\n");
out:
    return 0;
}
