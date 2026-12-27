// Shared, interruptible control motion. Sample on the UI thread only.
#pragma once
#include <cmath>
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
// Moect's annual report selector. The indicator travels in tab units, so
// relayout, DPI changes and right-to-left layouts share the same timeline.
struct SegmentMotion {
    enum Track { Indicator, Ink, Feedback };
    float value = 0, from = 0, target = 0;
    double start = -1;
    bool advance(float next, double now, Track track, bool snap = false);
};
// QQ Chat Exporter's sidebar uses two near-critically damped springs.
// Return the distance still to travel, independent of the display refresh rate.
struct TabFoldMotion {
    float width, opacity, blur;
    static TabFoldMotion at(double ms) {
        auto remaining = [](double t, double stiffness, double damping, double mass) {
            if (t <= 0) return 1.f;
            t *= .001;
            double decay = damping / (2 * mass);
            double w = sqrt(stiffness / mass - decay * decay);
            return (float)(exp(-decay * t) * (cos(w * t) + decay * sin(w * t) / w));
        };
        if (ms >= 520) return {0, 0, 1};
        float shell = remaining(ms, 260, 30, .9);
        float content = remaining(ms - 30, 320, 32, .82);
        return {shell, shell * content, 1.f - shell};
    }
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
