// A single high-resolution, demand-driven clock for the native controls.
// The worker only posts wakeups. HWND access, layout and painting stay on the UI thread.
namespace Mo {
double frameTime(){return nowMs();}
constexpr UINT frameMessage=WM_APP+0x62a;
constexpr UINT_PTR watchID=0x4d4601;
struct PulseTarget {HWND hwnd;UINT_PTR id;};
struct FrameClock {
    HWND dispatch=nullptr;
    HANDLE cancel=nullptr,arm=nullptr,alarm=nullptr,thread=nullptr;
    static constexpr int capacity=64;
    PulseTarget items[capacity]{};
    int count=0;bool waiting=false;
    double hz=60.;
    bool contains(HWND h,UINT_PTR id)const{
        for(int i=0;i<count;i++)if(items[i].hwnd==h&&items[i].id==id)return true;
        return false;
    }
    void forget(HWND h,UINT_PTR id){
        for(int i=count-1;i>=0;i--)if(items[i].hwnd==h&&(id==0||items[i].id==id))items[i]=items[--count];
    }
    void request(){
        if(count&&!waiting){waiting=true;SetEvent(arm);}
    }
    void tick(){
        waiting=false;
        PulseTarget copy[capacity];int n=count;
        HWND repaint[capacity];int pending=0;
        memcpy(copy,items,sizeof(PulseTarget)*n);
        if(n)request();
        for(int i=0;i<n;i++){
            HWND h=copy[i].hwnd;auto id=copy[i].id;
            if(!contains(h,id))continue;
            if(!IsWindow(h)){forget(h,0);continue;}
            SendMessageW(h,WM_TIMER,id,0);
            if(std::find(repaint,repaint+pending,h)==repaint+pending)repaint[pending++]=h;
        }
        // Sample every track first. A window animating two controls only
        // needs to present the combined dirty area once per pulse.
        for(int i=0;i<pending;i++){
            if(IsWindowVisible(repaint[i]))UpdateWindow(repaint[i]);
        }
    }
    static LRESULT CALLBACK proc(HWND h,UINT m,WPARAM w,LPARAM l){
        if(m==WM_NCCREATE)SetWindowLongPtrW(h,GWLP_USERDATA,(LONG_PTR)((CREATESTRUCTW*)l)->lpCreateParams);
        auto a=(FrameClock*)GetWindowLongPtrW(h,GWLP_USERDATA);
        if(a&&m==frameMessage){a->tick();return 0;}
        return DefWindowProcW(h,m,w,l);
    }
    static DWORD WINAPI worker(void* data){
        auto a=(FrameClock*)data;
        HANDLE work[]={a->cancel,a->arm},timeout[]={a->cancel,a->alarm};
        LARGE_INTEGER freq{},now{};QueryPerformanceFrequency(&freq);
        LONGLONG due=0,period=0;
        while(WaitForMultipleObjects(2,work,FALSE,INFINITE)==WAIT_OBJECT_0+1){
            QueryPerformanceCounter(&now);
            if(!period||now.QuadPart>due+period*4){
                DWM_TIMING_INFO info{};info.cbSize=sizeof(info);
                double interval=1./a->hz;
                if(SUCCEEDED(DwmGetCompositionTimingInfo(nullptr,&info))&&info.qpcRefreshPeriod>0){
                    const double candidate=(double)info.qpcRefreshPeriod/freq.QuadPart;
                    if(candidate>=.002&&candidate<=.035)interval=candidate;
                }
                period=std::max(1LL,(LONGLONG)(interval*freq.QuadPart+.5));
                due=info.qpcVBlank>0?(LONGLONG)info.qpcVBlank:now.QuadPart;
                due+=((now.QuadPart-due)/period)*period;
            }
            do{due+=period;}while(due<now.QuadPart);
            LARGE_INTEGER wait{};wait.QuadPart=-std::max(1LL,(due-now.QuadPart)*10000000LL/freq.QuadPart);
            if(SetWaitableTimer(a->alarm,&wait,0,nullptr,nullptr,FALSE)){
                if(WaitForMultipleObjects(2,timeout,FALSE,INFINITE)!=WAIT_OBJECT_0+1)break;
            }else Sleep(8);
            // A full UI queue must not permanently strand waiting=true.
            while(!PostMessageW(a->dispatch,frameMessage,0,0)){
                if(WaitForSingleObject(a->cancel,8)!=WAIT_TIMEOUT)return 0;
            }
        }
        return 0;
    }
    bool init(HWND source){
        if(thread)return true;
        HDC dc=GetDC(source);int rate=GetDeviceCaps(dc,VREFRESH);ReleaseDC(source,dc);
        if(rate>=30&&rate<=500)hz=rate;
        WNDCLASSW wc{};wc.hInstance=GetModuleHandleW(nullptr);wc.lpfnWndProc=proc;wc.lpszClassName=L"MoPDF.FrameClock";
        RegisterClassW(&wc);
        dispatch=CreateWindowExW(0,wc.lpszClassName,L"",0,0,0,0,0,HWND_MESSAGE,nullptr,wc.hInstance,this);
        cancel=CreateEventW(nullptr,TRUE,FALSE,nullptr);arm=CreateEventW(nullptr,FALSE,FALSE,nullptr);
        alarm=CreateWaitableTimerExW(nullptr,nullptr,0x00000002,TIMER_ALL_ACCESS);
        if(!alarm)alarm=CreateWaitableTimerW(nullptr,FALSE,nullptr);
        if(dispatch&&cancel&&arm&&alarm)thread=CreateThread(nullptr,0,worker,this,0,nullptr);
        if(!thread){shutdown();return false;}
        return true;
    }
    void shutdown(){
        if(cancel)SetEvent(cancel);
        if(thread)WaitForSingleObject(thread,INFINITE);
        for(HANDLE v:{thread,cancel,arm,alarm})if(v)CloseHandle(v);
        thread=cancel=arm=alarm=nullptr;
        if(dispatch)DestroyWindow(dispatch);
        dispatch=nullptr;waiting=false;count=0;
    }
};
static FrameClock frames;
static LRESULT CALLBACK observeFrame(HWND h,UINT m,WPARAM w,LPARAM l,UINT_PTR id,DWORD_PTR){
    if(m==WM_NCDESTROY){frames.forget(h,0);RemoveWindowSubclass(h,observeFrame,id);}
    return DefSubclassProc(h,m,w,l);
}
bool animate(HWND h,UINT_PTR id){
    if(!h)return false;
    if(frames.contains(h,id))return true;
    if(frames.count>=FrameClock::capacity||!frames.init(h)||!SetWindowSubclass(h,observeFrame,watchID,0))
        return SetTimer(h,id,USER_TIMER_MINIMUM,nullptr)!=0;
    KillTimer(h,id); // retire a fallback timer if a slot became available
    frames.items[frames.count++]={h,id};
    frames.request();return true;
}
void stop(HWND h,UINT_PTR id){
    if(frames.contains(h,id))frames.forget(h,id);
    else KillTimer(h,id);
}
void closeFrames(){releaseSwatches();press.discard();frames.shutdown();warmed(true);compositor.reset();}
}
