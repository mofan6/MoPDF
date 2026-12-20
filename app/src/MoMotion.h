// Shared, interruptible control motion. Sample on the UI thread only.
#pragma once
namespace Mo {
bool motion();
struct Spring {
    double start=0;
    float from=0,to=0;
    int duration=170;
    float val()const;
    bool running()const;
    void move(float x,bool instant=false);
};
// The two ends follow different curves. Both coordinates are row offsets,
// so each surface can keep its own resting length and corner radius.
struct BookmarkBar {
    struct Span {float top,bottom;};
    Span from{};
    float target=0;
    double start=0;
    static constexpr double duration=320;
    bool running(double now)const{return start&&now-start<duration;}
    Span at(double now)const;
    void move(float y,bool stretch,double now){
        from=stretch?at(now):Span{y,y};
        target=y;
        start=stretch?now:0;
    }
};
// A damped response that keeps the current position and momentum on retarget.
struct Glide {
    float value=0,speed=0,target=0;
    double stamp=0;
    bool moving=false;
    void advance(double now);
    void aim(float next,bool snap);
};
struct HoverTrack {
    Glide position;
    Spring opacity{0,0,0,115};
    void show(float next,bool snap=false);
    void hide(bool instant=false);
    bool running()const{return position.moving||opacity.running();}
};
}
