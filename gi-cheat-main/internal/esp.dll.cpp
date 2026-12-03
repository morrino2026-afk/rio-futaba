// ofx esp - in-process IL2CPP by-name resolution. No offsets, no metadata parse.
// cl /LD /std:c++17 /W4 /permissive- /EHsc /O2 esp.dll.cpp user32.lib gdi32.lib kernel32.lib
#include <windows.h>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace {
struct V3 { float x=0,y=0,z=0; };

struct Il2 {
    HMODULE mod=nullptr; void* domain=nullptr;
    using F1=void*(*)(); using F2=void**(*)(void*,size_t*); using F3=void*(*)(void*);
    using F4=void*(*)(void*,const char*,const char*); using F5=void*(*)(void*,const char*,int);
    using F6=void*(*)(void*,const char*); using F7=const void*(*)(void*,void**);
    using F8=void*(*)(const void*); using F9=void(*)(const void*,void*);
    using FA=void(*)(void*,const void*,void*); using FB=void*(*)(const void*,void*,void**,void**);
    using FC=const uint16_t*(*)(void*); using FD=int(*)(void*);
    using FE=uintptr_t(*)(void*); using FF=void*(*)(void*,uintptr_t);
    using FG=void*(*)(void*);
    F1 domain_get=nullptr; F2 domain_assemblies=nullptr; F3 assembly_image=nullptr;
    F4 class_from_name=nullptr; F5 method_from_name=nullptr; F6 field_from_name=nullptr;
    F7 class_get_fields=nullptr; F8 field_type=nullptr; FG type_class=nullptr;
    F9 field_static_get=nullptr; FA field_get=nullptr; FB invoke=nullptr;
    FC str_chars=nullptr; FD str_len=nullptr; FE arr_len=nullptr; FF arr_get=nullptr;
    FG object_class=nullptr; FG thread_attach=nullptr;

    template<class T> T sym(const char* n){ return reinterpret_cast<T>(GetProcAddress(mod,n)); }
    bool init(){
        mod=GetModuleHandleW(L"GameAssembly.dll"); if(!mod) return false;
        domain_get=sym<F1>("il2cpp_domain_get");
        domain_assemblies=sym<F2>("il2cpp_domain_get_assemblies");
        assembly_image=sym<F3>("il2cpp_assembly_get_image");
        class_from_name=sym<F4>("il2cpp_class_from_name");
        method_from_name=sym<F5>("il2cpp_class_get_method_from_name");
        field_from_name=sym<F6>("il2cpp_class_get_field_from_name");
        class_get_fields=sym<F7>("il2cpp_class_get_fields");
        field_type=sym<F8>("il2cpp_field_get_type");
        type_class=sym<FG>("il2cpp_type_get_class_or_element_class");
        field_static_get=sym<F9>("il2cpp_field_static_get_value");
        field_get=sym<FA>("il2cpp_field_get_value");
        invoke=sym<FB>("il2cpp_runtime_invoke");
        str_chars=sym<FC>("il2cpp_string_chars"); str_len=sym<FD>("il2cpp_string_length");
        arr_len=sym<FE>("il2cpp_array_length"); arr_get=sym<FF>("il2cpp_array_get");
        object_class=sym<FG>("il2cpp_object_get_class");
        thread_attach=sym<FG>("il2cpp_thread_attach");
        if(!domain_get||!domain_assemblies||!assembly_image||!class_from_name||
           !method_from_name||!field_from_name||!class_get_fields||!field_type||
           !type_class||!field_static_get||!field_get||!invoke||!str_chars||
           !str_len||!arr_len||!arr_get||!object_class||!thread_attach) return false;
        domain=domain_get(); if(!domain) return false;
        thread_attach(domain); return true;
    }
    void* find_class(const char* ns,const char* name){
        size_t n=0; void** as=domain_assemblies(domain,&n); if(!as) return nullptr;
        for(size_t i=0;i<n;++i){ void* im=assembly_image(as[i]); if(!im) continue;
            void* c=class_from_name(im,ns,name); if(c) return c; }
        return nullptr;
    }
    void* method(void* c,const char* n,int p=0){ return c?method_from_name(c,n,p):nullptr; }
    void* call(void* m,void* self,void** args=nullptr){ return m?invoke(m,self,args,nullptr):nullptr; }
    void* singleton(void* c){
        if(!c) return nullptr;
        for(const char* n:{"Instance","get_Instance","GetInstance"}){
            if(void* m=method(c,n,0)) if(void* v=call(m,nullptr)) return v; }
        void* it=nullptr;
        while(const void* f=class_get_fields(c,&it)){
            void* t=field_type(f);
            if(t&&type_class(t)==c){ void* v=nullptr; field_static_get(f,&v); if(v) return v; }
        }
        return nullptr;
    }
    std::string str(void* s){
        if(!s) return {}; const uint16_t* c=str_chars(s); int n=str_len(s);
        if(!c||n<=0||n>256) return {};
        int need=WideCharToMultiByte(CP_UTF8,0,reinterpret_cast<const wchar_t*>(c),n,nullptr,0,nullptr,nullptr);
        if(need<=0) return {}; std::string o((size_t)need,'\0');
        WideCharToMultiByte(CP_UTF8,0,reinterpret_cast<const wchar_t*>(c),n,o.data(),need,nullptr,nullptr);
        return o;
    }
};

struct Game {
    Il2 api; void* emgr=nullptr; void* base=nullptr; void* loading=nullptr; void* screen=nullptr;
    void* mMain=nullptr; void* mW2S=nullptr; void* mEnts=nullptr; void* mLocal=nullptr;
    void* mPos=nullptr; void* mActive=nullptr; void* mName=nullptr; void* mLoaded=nullptr;
    bool resolve(){
        if(!api.init()) return false;
        void* cam=api.find_class("UnityEngine","Camera");
        screen=api.find_class("UnityEngine","Screen");
        emgr=api.find_class("MoleMole","EntityManager");
        base=api.find_class("MoleMole","BaseEntity");
        loading=api.find_class("MoleMole","LoadingManager");
        mMain=api.method(cam,"get_main",0); mW2S=api.method(cam,"WorldToScreenPoint",1);
        mEnts=api.method(emgr,"GetEntities",0); mLocal=api.method(emgr,"GetLocalAvatarEntity",0);
        mPos=api.method(base,"GetRelativePosition",0); mActive=api.method(base,"IsActive",0);
        mName=api.method(base,"ToStringRelease",0); mLoaded=api.method(loading,"IsLoaded",0);
        return mMain&&mW2S&&mEnts&&mPos;
    }
    V3 pos(void* e){ void* r=api.call(mPos,e); return r?*reinterpret_cast<V3*>(r):V3{}; }
};

struct Item { float x=0,y=0,d=0; std::string name; };
struct Settings { std::atomic<bool> on{true}; };

class Overlay {
public:
    bool start(){
        WNDCLASSEXW wc{}; wc.cbSize=sizeof wc; wc.lpfnWndProc=&proc;
        wc.hInstance=GetModuleHandleW(nullptr); wc.lpszClassName=L"ofx_esp_v2";
        if(!RegisterClassExW(&wc)&&GetLastError()!=ERROR_CLASS_ALREADY_EXISTS) return false;
        x=GetSystemMetrics(SM_XVIRTUALSCREEN); y=GetSystemMetrics(SM_YVIRTUALSCREEN);
        w=GetSystemMetrics(SM_CXVIRTUALSCREEN); h=GetSystemMetrics(SM_CYVIRTUALSCREEN);
        hw=CreateWindowExW(WS_EX_LAYERED|WS_EX_TRANSPARENT|WS_EX_TOPMOST|WS_EX_NOACTIVATE|WS_EX_TOOLWINDOW,
            L"ofx_esp_v2",L"",WS_POPUP,x,y,w,h,nullptr,nullptr,wc.hInstance,nullptr);
        if(!hw) return false;
        HDC sc=GetDC(nullptr); dc=CreateCompatibleDC(sc);
        BITMAPINFO bi{}; bi.bmiHeader.biSize=sizeof(BITMAPINFOHEADER);
        bi.bmiHeader.biWidth=w; bi.bmiHeader.biHeight=-h; bi.bmiHeader.biPlanes=1;
        bi.bmiHeader.biBitCount=32; bi.bmiHeader.biCompression=BI_RGB;
        dib=CreateDIBSection(dc,&bi,DIB_RGB_COLORS,reinterpret_cast<void**>(&bits),nullptr,0);
        ReleaseDC(nullptr,sc); if(!dib){ DestroyWindow(hw); return false; }
        old=(HBITMAP)SelectObject(dc,dib);
        font=CreateFontW(14,0,0,0,FW_BOLD,0,0,0,DEFAULT_CHARSET,OUT_TT_PRECIS,
                         CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,FIXED_PITCH|FF_MODERN,L"Consolas");
        SelectObject(dc,font); SetBkMode(dc,TRANSPARENT);
        run=true; th=std::thread(&Overlay::loop,this); return true;
    }
    void stop(){ if(!run.exchange(false)) return; if(th.joinable()) th.join();
        if(dc){ SelectObject(dc,old); DeleteObject(dib); DeleteDC(dc); dc=nullptr; }
        if(font) DeleteObject(font); if(hw) DestroyWindow(hw); }
    void set(const std::vector<Item>& v){ std::lock_guard<std::mutex> lk(m); items=v; }
    bool alive() const { return run.load(); }
private:
    static LRESULT CALLBACK proc(HWND h,UINT m,WPARAM,LPARAM){ return m==WM_DESTROY?0:DefWindowProcW(h,m,0,0); }
    void text(int x,int y,const char* s,COLORREF c){ SetTextColor(dc,c); TextOutA(dc,x,y,s,(int)strlen(s)); }
    void frame(){
        if(!dc||!bits) return;
        size_t n=(size_t)w*h; memset(bits,0,n*4);
        std::vector<Item> v; { std::lock_guard<std::mutex> lk(m); v=items; }
        char line[160];
        if(settings.on) for(const Item& e:v){
            int cx=(int)e.x, cy=(int)e.y;
            if(cx<0||cy<0||cx>w||cy>h) continue;
            int half=6+(int)(700.f/(e.d+8.f)); if(half>70) half=70;
            HPEN p=CreatePen(PS_SOLID,1,RGB(0,230,255)); HGDIOBJ o=SelectObject(dc,p);
            SelectObject(dc,GetStockObject(NULL_BRUSH));
            Rectangle(dc,cx-half,cy-half*2,cx+half,cy);
            SelectObject(dc,o); DeleteObject(p);
            int ty=cy-2-half*2-16;
            if(!e.name.empty()){ snprintf(line,sizeof line,"%s",e.name.c_str());
                text(cx,ty,line,RGB(255,120,220)); ty-=16; }
            snprintf(line,sizeof line,"%.1f m",e.d);
            text(cx,ty,line,RGB(255,255,120));
        }
        text(12,12,"ofx esp | by-name",RGB(120,255,180));
        text(12,30,settings.on?"[F1] ON":"[F1] OFF",RGB(255,255,255));
        text(12,46,"[F9] UNLOAD",RGB(255,255,255));
        uint32_t* px=(uint32_t*)bits;
        for(size_t i=0;i<n;++i){ uint32_t v=px[i]; if(v&0x00FFFFFF) px[i]=v|0xFF000000; }
        POINT dst{x,y},src{0,0}; SIZE sz{w,h}; BLENDFUNCTION b{};
        b.BlendOp=AC_SRC_OVER; b.SourceConstantAlpha=255; b.AlphaFormat=AC_SRC_ALPHA;
        UpdateLayeredWindow(hw,nullptr,&dst,&sz,dc,&src,0,&b,ULW_ALPHA);
    }
    void loop(){ while(run.load()){ std::this_thread::sleep_for(std::chrono::milliseconds(16)); frame(); } }
    Settings settings; std::atomic<bool> run{false}; std::thread th; std::mutex m;
    std::vector<Item> items; HWND hw=nullptr; HDC dc=nullptr; HBITMAP dib=nullptr,old=nullptr;
    HFONT font=nullptr; void* bits=nullptr; int x=0,y=0,w=0,h=0;
};

HMODULE g_mod=nullptr; Settings g_set;

std::vector<Item> collect(Game& g){
    std::vector<Item> out;
    void* mgr=g.api.singleton(g.emgr); if(!mgr) return out;
    void* list=g.api.call(g.mEnts,mgr); if(!list) return out;
    void* lc=g.api.object_class(list);
    void* sf=g.api.field_from_name(lc,"size"); void* af=g.api.field_from_name(lc,"items");
    if(!sf||!af) return out;
    int32_t size=0; g.api.field_get(list,sf,&size);
    if(size<=0||size>2048) size=size>0?2048:0;
    void* arr=nullptr; g.api.field_get(list,af,&arr); if(!arr) return out;
    uintptr_t len=g.api.arr_len(arr); if(len>(uintptr_t)size) len=(uintptr_t)size;
    void* cam=g.api.call(g.mMain,nullptr); if(!cam) return out;
    for(uintptr_t i=0;i<len;++i){
        void* slot=g.api.arr_get(arr,i); if(!slot) continue;
        void* e=*reinterpret_cast<void**>(slot); if(!e) continue;
        if(g.mActive){ uint8_t a=0; if(void* r=g.api.call(g.mActive,e)) a=*reinterpret_cast<uint8_t*>(r); if(!a) continue; }
        V3 p=g.pos(e); if(p.x==0&&p.y==0&&p.z==0) continue;
        void* args[1]={&p}; void* r=g.api.call(g.mW2S,cam,args); if(!r) continue;
        V3 s=*reinterpret_cast<V3*>(r); if(s.z<1.f) continue;
        Item it; it.x=s.x; it.y=s.y;
        if(g.mName){ if(void* n=g.api.call(g.mName,e)) it.name=g.api.str(n); }
        out.push_back(std::move(it));
    }
    return out;
}

void worker(){
    Game g; if(!g.resolve()) return;
    Overlay ov; if(!ov.start()) return;
    while(ov.alive()){
        if(GetAsyncKeyState(VK_F9)&1) break;
        if(GetAsyncKeyState(VK_F1)&1) g_set.on=!g_set.on;
        ov.set(collect(g));
        std::this_thread::sleep_for(std::chrono::milliseconds(33));
    }
    ov.stop();
}
} // namespace

DWORD WINAPI entry(void*){ worker(); FreeLibraryAndExitThread(g_mod,0); }
BOOL APIENTRY DllMain(HMODULE m,DWORD r,LPVOID){
    if(r==DLL_PROCESS_ATTACH){ g_mod=m; DisableThreadLibraryCalls(m);
        CreateThread(nullptr,0,&entry,nullptr,0,nullptr); }
    return TRUE;
}
