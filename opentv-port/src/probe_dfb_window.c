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
typedef DFBResult (*LayerGetSurfaceFn)(void*, void**);
typedef DFBResult (*LayerSetCoopFn)(void*, int);
typedef DFBResult (*GetWindowFn)(void*, unsigned int, void**);
typedef DFBResult (*CreateWindowFn)(void*, void*, void**);

/* IDirectFBWindow common early slots (guessing): AddRef,Release,GetID,GetPosition,GetSize,GetSurface,RaiseToTop,Lower,SetOpacity,SetStackingClass,... */
typedef DFBResult (*WinGetSurfaceFn)(void*, void**);
typedef DFBResult (*WinRaiseFn)(void*);
typedef DFBResult (*WinSetOpacityFn)(void*, unsigned char);
typedef DFBResult (*WinSetStackingFn)(void*, int);
typedef DFBResult (*WinGetSizeFn)(void*, int*, int*);

typedef DFBResult (*SurfGetSizeFn)(void*, int*, int*);
typedef DFBResult (*SurfSetColorFn)(void*, uint8_t, uint8_t, uint8_t, uint8_t);
typedef DFBResult (*SurfFillRectFn)(void*, int, int, int, int);
typedef DFBResult (*SurfFlipFn)(void*, void*, unsigned int);
typedef DFBResult (*SurfClearFn)(void*, uint8_t, uint8_t, uint8_t, uint8_t);

static DFBErrorStringFn pErr;
static const char *E(DFBResult r){ return pErr?pErr(r):"?"; }

static void dump(const char *name, void *obj, int n){
    unsigned long *p=(unsigned long*)obj;
    printf("%s=%p\n", name, obj);
    for(int i=0;i<n;i++) printf("  %s[%02d]=0x%08lx\n", name, i, p[i]);
    fflush(stdout);
}

int main(int argc, char **argv){
    int hold = (argc>1)?atoi(argv[1]):10;
    setenv("DFBARGS","system=fbdev,wm=sawman,no-cursor,no-sighandler,module-dir=/vendor/lib/dfb/directfb-1.7-1",0);
    void *lib=dlopen("/vendor/lib/dfb/libdirectfb-1.7.so.1",RTLD_NOW|RTLD_GLOBAL);
    if(!lib){ printf("dlopen %s\n", dlerror()); return 2; }
    DFBInitFn pInit=dlsym(lib,"DirectFBInit");
    DFBCreateFn pCreate=dlsym(lib,"DirectFBCreate");
    pErr=dlsym(lib,"DirectFBErrorString");
    int ac=1; char *avv[]={"probe",NULL}; char **av=avv;
    DFBResult r=pInit(&ac,&av); printf("init=%d %s\n",r,E(r));
    void *dfb=NULL; r=pCreate(&dfb); printf("create=%d %s dfb=%p\n",r,E(r),dfb);
    if(r||!dfb) return 1;

    GetLayerFn getLayer=(GetLayerFn)(((unsigned long*)dfb)[14]);
    void *layer=NULL; r=getLayer(dfb,0,&layer);
    printf("GetDisplayLayer(0)=%d %s layer=%p\n",r,E(r),layer);
    if(r||!layer) return 1;
    dump("layer", layer, 40);

    unsigned long *lv=(unsigned long*)layer;
    GetWindowFn getWindow=(GetWindowFn)lv[34]; /* IDirectFBDisplayLayer_GetWindow */
    CreateWindowFn createWindow=(CreateWindowFn)lv[33]; /* IDirectFBDisplayLayer_CreateWindow */

    /* Try getting existing windows */
    for(unsigned int id=0; id<=8; id++){
        void *w=NULL;
        if(getWindow){ r=getWindow(layer,id,&w); printf("GetWindow(%u)=%d %s w=%p\n",id,r,E(r),w); if(r==0 && w) dump("win",w,40); }
    }

    /* Try creating a window with best-guess DFBWindowDescription (zeroed buffer).
     * Try several flag layouts for DirectFB 1.7.x */
    struct {
        uint32_t flags, caps, options;
        int posx, posy, width, height;
        int pixelformat, surface_caps;
        uint32_t padding[32];
    } desc1;
    memset(&desc1,0,sizeof(desc1));
    /* common 1.7: flags bits: POSX=1,POSY=2,WIDTH=4,HEIGHT=8,SURFACE_CAPS=0x40,CAPS=0x100,STACKING=0x200,OPTIONS=0x400 vary; try a couple sets */
    desc1.flags = 0x0000000f; /* posx,posy,width,height */
    desc1.posx=60; desc1.posy=60; desc1.width=500; desc1.height=300;

    void *win=NULL;
    if(createWindow){
        r=createWindow(layer,&desc1,&win);
        printf("CreateWindow(guess1 flags=0x%x)=%d %s win=%p\n",desc1.flags,r,E(r),win);
        if(r==0 && win) dump("cwin",win,48);
    }

    if(!win && createWindow){
        memset(&desc1,0,sizeof(desc1));
        desc1.flags = 0x00000007; /* pos/size minimal */
        desc1.posx=60; desc1.posy=60; desc1.width=500; desc1.height=300;
        r=createWindow(layer,&desc1,&win);
        printf("CreateWindow(guess2 flags=0x%x)=%d %s win=%p\n",desc1.flags,r,E(r),win);
        if(r==0 && win) dump("cwin",win,48);
    }

    printf("holding %ds\n", hold); fflush(stdout); sleep(hold);
    printf("done\n");
    return 0;
}
