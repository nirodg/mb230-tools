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
typedef DFBResult (*WinGetSurfaceFn)(void*, void**);
typedef DFBResult (*WinRaiseToTopFn)(void*);
typedef DFBResult (*SurfGetSizeFn)(void*, int*, int*);
typedef DFBResult (*SurfSetColorFn)(void*, uint8_t, uint8_t, uint8_t, uint8_t);
typedef DFBResult (*SurfFillRectFn)(void*, int, int, int, int);
typedef DFBResult (*SurfClearFn)(void*, uint8_t, uint8_t, uint8_t, uint8_t);
typedef DFBResult (*SurfFlipFn)(void*, void*, unsigned int);

static DFBErrorStringFn pErr;
static const char *E(DFBResult r){ return pErr?pErr(r):"?"; }

static void dump(const char *name, void *obj, int n){
    unsigned long *p=(unsigned long*)obj;
    printf("%s=%p\n", name, obj);
    for(int i=0;i<n;i++) printf("  %s[%02d]=0x%08lx\n", name, i, p[i]);
    fflush(stdout);
}

int main(int argc,char**argv){
    int hold=(argc>1)?atoi(argv[1]):12;
    unsigned int lid=(argc>2)?(unsigned int)atoi(argv[2]):0;
    setenv("DFBARGS","system=fbdev,wm=sawman,no-cursor,no-sighandler,module-dir=/vendor/lib/dfb/directfb-1.7-1",0);
    void *lib=dlopen("/vendor/lib/dfb/libdirectfb-1.7.so.1",RTLD_NOW|RTLD_GLOBAL);
    if(!lib){ printf("dlopen %s\n", dlerror()); return 2; }
    DFBInitFn pInit=dlsym(lib,"DirectFBInit");
    DFBCreateFn pCreate=dlsym(lib,"DirectFBCreate");
    pErr=dlsym(lib,"DirectFBErrorString");
    int ac=1; char *avv[]={"probe",NULL}; char **av=avv;
    pInit(&ac,&av);
    void *dfb=NULL; DFBResult r=pCreate(&dfb);
    if(r||!dfb){ printf("create fail %d\n",r); return 1; }
    GetLayerFn getLayer=(GetLayerFn)(((unsigned long*)dfb)[14]);
    void *layer=NULL; r=getLayer(dfb,lid,&layer);
    printf("layer%u=%p r=%d\n",lid,layer,r);
    if(r||!layer) return 1;
    unsigned long *lv=(unsigned long*)layer;
    CreateWindowFn createWindow=(CreateWindowFn)lv[33];

    uint32_t d[64]; memset(d,0,sizeof(d));
    d[0]=0x0f; /* posx,posy,width,height */
    d[2]=100; d[3]=100; d[4]=700; d[5]=400;
    void *win=NULL; r=createWindow(layer,d,&win);
    printf("CreateWindow=%d %s win=%p\n",r,E(r),win);
    if(r||!win) return 1;

    unsigned long *wv=(unsigned long*)win;
    WinGetSurfaceFn winGetSurface=(WinGetSurfaceFn)wv[10]; /* IDirectFBWindow_GetSurface */
    WinRaiseToTopFn raiseToTop=(WinRaiseToTopFn)wv[33];    /* IDirectFBWindow_RaiseToTop */

    void *surf=NULL; r=winGetSurface?winGetSurface(win,&surf):-1;
    printf("win GetSurface=%d %s surf=%p\n",r,E(r),surf);
    if(r||!surf) return 1;
    dump("wsurf", surf, 48);

    if(raiseToTop){ r=raiseToTop(win); printf("RaiseToTop=%d %s\n",r,E(r)); }

    unsigned long *sv=(unsigned long*)surf;
    /* try same draw slots as layer surface: GetSize[7], SetColor[26], FillRect[42], Clear[23], Flip[20] */
    SurfGetSizeFn getSize=(SurfGetSizeFn)sv[7];
    SurfSetColorFn setColor=(SurfSetColorFn)sv[26];
    SurfFillRectFn fillRect=(SurfFillRectFn)sv[42];
    SurfClearFn clearFn=(SurfClearFn)sv[23];
    SurfFlipFn flipFn=(SurfFlipFn)sv[20]; /* may be Window_Flip for window surfaces */

    int w=0,h=0; if(getSize){ r=getSize(surf,&w,&h); printf("GetSize=%d %s %dx%d\n",r,E(r),w,h); }
    printf("drawing window content...\n"); fflush(stdout);
    if(clearFn){ r=clearFn(surf,0,40,80,220); printf("Clear=%d %s\n",r,E(r)); }
    if(setColor){ r=setColor(surf,0,255,0,220); printf("SetColor=%d %s\n",r,E(r)); }
    if(fillRect && w>0 && h>0){ r=fillRect(surf,20,20,w-40,80); printf("FillRect=%d %s\n",r,E(r)); }
    if(flipFn){ r=flipFn(surf,NULL,0); printf("Flip=%d %s\n",r,E(r)); }

    printf("WINDOW VISIBLE? holding %ds\n", hold); fflush(stdout); sleep(hold);
    printf("done\n");
    return 0;
}
