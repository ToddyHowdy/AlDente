#pragma once
#include <GLFW/glfw3.h>
#include <filesystem>
#include <fstream>
#include <algorithm>
#include <vector>
#include <utility>

namespace aldente {
// Only the focused Al Dente window can supply input. The bridge expires the
// snapshot if the viewer stops refreshing it. Unity KeyCode values are stable
// across the 2018 legacy input API; GLFW values are translated here.
class InputForward {
public:
    explicit InputForward(std::filesystem::path path):path_(std::move(path)) {}
    ~InputForward(){ release(); }
    void release() {
        if (active_) { std::error_code ec; std::filesystem::remove(path_,ec); }
        active_=false;
    }
    void tick(GLFWwindow* window,bool enabled,double now) {
        if (!enabled || path_.empty()) {release();return;}
        if (now<next_) return;
        next_=now+1./120.;
        bool focus=glfwGetWindowAttrib(window,GLFW_FOCUSED)==GLFW_TRUE;
        int w=0,h=0; double x=0,y=0;
        glfwGetWindowSize(window,&w,&h); glfwGetCursorPos(window,&x,&y);
        std::vector<int> keys;
        auto add=[&](int glfw,int unity){if(focus && glfwGetKey(window,glfw)==GLFW_PRESS) keys.push_back(unity);};
        for(int i=0;i<26;++i) add(GLFW_KEY_A+i,97+i);
        for(int i=0;i<10;++i) {add(GLFW_KEY_0+i,48+i);add(GLFW_KEY_KP_0+i,256+i);}
        for(int i=0;i<12;++i) add(GLFW_KEY_F1+i,282+i);
        // F2-F6 and F10 are viewer controls; never forward them.
        keys.erase(std::remove_if(keys.begin(),keys.end(),[](int k){return (k>=283&&k<=287)||k==291;}),keys.end());
        for(auto pair:std::vector<std::pair<int,int>>{{GLFW_KEY_SPACE,32},{GLFW_KEY_ENTER,13},{GLFW_KEY_KP_ENTER,271},{GLFW_KEY_ESCAPE,27},{GLFW_KEY_TAB,9},{GLFW_KEY_BACKSPACE,8},{GLFW_KEY_DELETE,127},{GLFW_KEY_UP,273},{GLFW_KEY_DOWN,274},{GLFW_KEY_RIGHT,275},{GLFW_KEY_LEFT,276},{GLFW_KEY_INSERT,277},{GLFW_KEY_HOME,278},{GLFW_KEY_END,279},{GLFW_KEY_PAGE_UP,280},{GLFW_KEY_PAGE_DOWN,281},{GLFW_KEY_RIGHT_SHIFT,303},{GLFW_KEY_LEFT_SHIFT,304},{GLFW_KEY_RIGHT_CONTROL,305},{GLFW_KEY_LEFT_CONTROL,306},{GLFW_KEY_RIGHT_ALT,307},{GLFW_KEY_LEFT_ALT,308},{GLFW_KEY_MINUS,45},{GLFW_KEY_EQUAL,61},{GLFW_KEY_COMMA,44},{GLFW_KEY_PERIOD,46},{GLFW_KEY_SLASH,47}}) add(pair.first,pair.second);
        for(int i=0;i<3;++i) if(focus && glfwGetMouseButton(window,i)==GLFW_PRESS) keys.push_back(323+i);
        auto temp=path_; temp+=".tmp";
        {
            std::ofstream out(temp,std::ios::trunc);
            out<<"ADI1\n"<<(focus?1:0)<<'\n'<<std::clamp(x/std::max(w,1),0.,1.)<<' '<<std::clamp(1.-y/std::max(h,1),0.,1.)<<'\n';
            for(int key:keys) out<<key<<' ';
            out<<'\n'; out.close();
            if(!out) {release();return;}
        }
        std::error_code ec; std::filesystem::rename(temp,path_,ec);
        if(ec) {std::filesystem::remove(temp,ec);release();return;}
        active_=true;
    }
private:
    std::filesystem::path path_;
    bool active_=false;
    double next_=0;
};
}
