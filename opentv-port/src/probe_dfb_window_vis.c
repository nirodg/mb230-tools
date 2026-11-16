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
typedef DFBResult (*WinGetSizeFn)(void*, int*, int*);
typedef DFBResult (*WinGetPosFn)(void*, int*, int*);
typedef DFBResult (*WinReleaseFn)(void*);
typedef DFBResult (*WinGetSurfaceFn)(void*, void**);
typedef DFBResult (*WinRaiseFn)(void*);
typedef DFBResult (*WinSetOpacityFn)(void*, uint8_t);
typedef DFBResult (*WinSetStackingFn)(void*, int);
typedef DFBResult (*WinSetBoundsFn)(void*, int,int,int,int);
typedef DFBResult (*SurfSetColorFn)(void*, uint8_t,uint8_t,uint8_t,uint8_t);
typedef DFBResult (*SurfFillRectFn)(void*, int,int,int,int);
typedef DFBResult (*SurfClearFn)(void*, uint8_t,uint8_t,uint8_t,uint8_t);
typedef DFBResult (*SurfFlipFn)(void*, void*, unsigned int);
typedef DFBResult (*SurfGetSizeFn)(void*, int*, int*);
typedef DFBResult (*SurfReleaseFn)(void*);

static DFBErrorStringFn pErr;
static const char *E(DFBResult r){ return pErr?pErr(r):"?"; }

int main(int argc,char**argv){
    unsigned int lid=(argc>1)?(unsigned int)atoi(argv[1]):0;
    int stacking=(argc>2)?atoi(argv[2]):2; /* try UPPER=2 */
    int hold=(argc>3)?atoi(argv[3]):8;
    setenv("DFBARGS","system=fbdev,wm=sawman,no-cursor,no-sighandler,module-dir=/vendor/lib/dfb/directfb-1.7-1",0);
    void *lib=dlopen("/vendor/lib/dfb/libdirectfb-1.7.so.1",RTLD_NOW|RTLD_GLOBAL);
    if(!lib){ printf("dlopen %s\n", dlerror()); return 2; }
    DFBInitFn pInit=dlsym(lib,"DirectFBInit");
    DFBCreateFn pCreate=dlsym(lib,"DirectFBCreate");
    pErr=dlsym(lib,"DirectFBErrorString");
    int ac=1; char *avv[]={"probe",NULL}; char **av=avv;
    pInit(&ac,&av);
    void *dfb=NULL; DFBResult r=pCreate(&dfb);
    if(r||!dfb) return 1;
    GetLayerFn getLayer=(GetLayerFn)(((unsigned long*)dfb)[14]);
    void *layer=NULL; r=getLayer(dfb,lid,&layer);
    printf("layer%u=%p r=%d %s\n",lid,layer,r,E(r));
    if(r||!layer) return 1;
    unsigned long *lv=(unsigned long*)layer;
    CreateWindowFn createWindow=(CreateWindowFn)lv[33];

    uint32_t d[64]; memset(d,0,sizeof(d));
    d[0]=0x0f; d[2]=50; d[3]=50; d[4]=400; d[5]=300;
    void *win=NULL; r=createWindow(layer,d,&win);
    printf("CreateWindow=%d %s win=%p\n",r,E(r),win);
    if(r||!win) return 1;
    unsigned long *wv=(unsigned long*)win;

    WinGetSizeFn getSize=(WinGetSizeFn)wv[7];
    WinGetPosFn getPos=(WinGetPosFn)wv[6];
    WinGetSurfaceFn getSurf=(WinGetSurfaceFn)wv[10];
    WinRaiseFn raiseToTop=(WinRaiseFn)wv[33];
    WinSetOpacityFn setOpacity=(WinSetOpacityFn)wv[22];
    WinSetStackingFn setStacking=(WinSetStackingFn)wv[30];
    int w=0,h=0,x=0,y=0;
    if(getSize){ r=getSize(win,&w,&h); printf("WinSize=%d %s %dx%d\n",r,E(r),w,h); }
    if(getPos){ r=getPos(win,&x,&y); printf("WinPos=%d %s %d,%d\n",r,E(r),x,y); }

    if(setStacking){ r=setStacking(win,stacking); printf("SetStackingClass(%d)=%d %s\n",stacking,r,E(r)); }
    if(setOpacity){ r=setOpacity(win,255); printf("SetOpacity(255)=%d %s\n",r,E(r)); }
    if(raiseToTop){ r=raiseToTop(win); printf("RaiseToTop=%d %s\n",r,E(r)); }

    void *surf=NULL; r=getSurf?getSurf(win,&surf):-1;
    printf("GetSurface=%d %s surf=%p\n",r,E(r),surf);
    if(surf){
        unsigned long *sv=(unsigned long*)surf;
        SurfGetSizeFn sgs=(SurfGetSizeFn)sv[7];
        SurfClearFn clearFn=(SurfClearFn)sv[23];
        SurfSetColorFn sc=(SurfSetColorFn)sv[26];
        SurfFillRectFn fr=(SurfFillRectFn)sv[42];
        SurfFlipFn fl=(SurfFlipFn)sv[20];
        int sw=0,sh=0; if(sgs) sgs(surf,&sw,&sh);
        printf("SurfSize=%dx%d\n",sw,sh);
        if(clearFn){ r=clearFn(surf,255,0,0,255); printf("Clear(red)=%d %s\n",r,E(r)); }
        if(sc && fr && sw>0 && sh>0){ sc(surf,0,255,0,255); fr(surf,10,10,sw-20,sh-20); printf("drew green inner\n"); }
        if(fl){ r=fl(surf,NULL,0); printf("Flip=%d %s\n",r,E(r)); }
        printf("VISIBLE? (layer%u stacking=%d) holding %ds\n",lid,stacking,hold); fflush(stdout); sleep(hold);
        SurfReleaseFn srel=(SurfReleaseFn)sv[4]; if(srel) srel(surf);
    }
    WinReleaseFn wrel=(WinReleaseFn)wv[4]; if(wrel) wrel(win);
    printf("clean exit\n");
    return 0;
}
