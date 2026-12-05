#include "renderer.hpp"
#include "live.hpp"
#include "session.hpp"
#include "takeover.hpp"
#include "input_forward.hpp"
#include <memory>
#include <charconv>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <iostream>
#include <string_view>
#include <string>
#include <stdexcept>

namespace {
glm::vec3 vector(const std::array<float,3>& v) { return {v[0],v[1],v[2]}; }
// Construct a proper right-handed frame from the reflected Unity forward/up.
glm::mat4 poseMatrix(const aldente::Pose& pose) {
    auto f=glm::normalize(vector(pose.forward));
    auto r=glm::normalize(glm::cross(f,vector(pose.up)));
    auto u=glm::cross(r,f);
    return glm::mat4(glm::vec4(r,0),glm::vec4(u,0),glm::vec4(-f,0),glm::vec4(vector(pose.position),1));
}
glm::mat4 liveCameraMatrix(const aldente::LiveFrame& frame,float aspect) {
    auto projection=glm::perspective(glm::radians(frame.fov),aspect,frame.nearPlane,frame.farPlane);
    projection[1][1]*=-1.f;
    return projection*glm::inverse(poseMatrix(frame.camera));
}
class FlyCamera {
public:
    explicit FlyCamera(const aldente::Scene& scene) {
        glm::vec3 low(scene.minimum[0],scene.minimum[1],scene.minimum[2]);
        glm::vec3 high(scene.maximum[0],scene.maximum[1],scene.maximum[2]);
        center_=(low+high)*.5f;
        radius_=std::max(glm::length(high-low)*.5f,1.f);
        reset();
        if (scene.hasCamera) {
            glm::vec3 direction(scene.cameraForward[0],scene.cameraForward[1],scene.cameraForward[2]);
            if (glm::length(direction)>.001f) {
                captured_=true; capturedPosition_={scene.cameraPosition[0],scene.cameraPosition[1],scene.cameraPosition[2]};
                direction=glm::normalize(direction);
                capturedPitch_=glm::degrees(std::asin(std::clamp(direction.y,-1.f,1.f)));
                capturedYaw_=glm::degrees(std::atan2(direction.z,direction.x));
                useCapture();
            }
        }
    }
    void adopt(const aldente::Pose& pose) {
        position_=vector(pose.position);
        const auto forward=glm::normalize(vector(pose.forward));
        yaw_=glm::degrees(std::atan2(forward.z,forward.x));
        pitch_=std::clamp(glm::degrees(std::asin(std::clamp(forward.y,-1.f,1.f))),-89.f,89.f);
    }
    void releaseMouse(GLFWwindow* window) {
        if (looking_) glfwSetInputMode(window,GLFW_CURSOR,GLFW_CURSOR_NORMAL);
        looking_=false;
    }
    void update(GLFWwindow* window,float dt) {
        if (glfwGetKey(window,GLFW_KEY_HOME)==GLFW_PRESS) reset();
        if (glfwGetKey(window,GLFW_KEY_C)==GLFW_PRESS && captured_) useCapture();
        bool looking=glfwGetMouseButton(window,GLFW_MOUSE_BUTTON_RIGHT)==GLFW_PRESS;
        if (looking!=looking_) {
            glfwSetInputMode(window,GLFW_CURSOR,looking?GLFW_CURSOR_DISABLED:GLFW_CURSOR_NORMAL);
            glfwGetCursorPos(window,&lastX_,&lastY_); looking_=looking;
        }
        if (looking_) {
            double x,y; glfwGetCursorPos(window,&x,&y);
            yaw_+=float(x-lastX_)*.12f; pitch_=std::clamp(pitch_-float(y-lastY_)*.12f,-89.f,89.f);
            lastX_=x; lastY_=y;
        }
        auto key=[&](int k){return glfwGetKey(window,k)==GLFW_PRESS;};
        auto forward=direction(); auto right=glm::normalize(glm::cross(forward,glm::vec3(0,1,0)));
        glm::vec3 move(0.f);
        if (key(GLFW_KEY_W)) move+=forward; if (key(GLFW_KEY_S)) move-=forward;
        if (key(GLFW_KEY_D)) move+=right; if (key(GLFW_KEY_A)) move-=right;
        if (key(GLFW_KEY_E) || key(GLFW_KEY_SPACE)) move.y+=1; if (key(GLFW_KEY_Q)) move.y-=1;
        float speed=std::max(radius_*.09f,3.f)*(key(GLFW_KEY_LEFT_SHIFT)?4.f:1.f)*(key(GLFW_KEY_LEFT_CONTROL)?.15f:1.f);
        if (glm::length(move)>.001f) position_+=glm::normalize(move)*speed*dt;
    }
    glm::mat4 matrix(float aspect) const {
        auto projection=glm::perspective(glm::radians(65.f),aspect,.1f,std::max(1000.f,radius_*12.f));
        projection[1][1]*=-1.f; // Vulkan framebuffer Y points down.
        return projection*glm::lookAt(position_,position_+direction(),glm::vec3(0,1,0));
    }
private:
    glm::vec3 center_{},position_{},capturedPosition_{};
    float radius_=1,yaw_=0,pitch_=0,capturedYaw_=0,capturedPitch_=0;
    double lastX_=0,lastY_=0; bool looking_=false,captured_=false;
    glm::vec3 direction() const {
        float y=glm::radians(yaw_),p=glm::radians(pitch_);
        return {std::cos(y)*std::cos(p),std::sin(p),std::sin(y)*std::cos(p)};
    }
    void reset() {
        position_=center_+glm::vec3(0,radius_*.8f,radius_*2.f);
        yaw_=-90.f; pitch_=glm::degrees(std::atan2(-.8f,2.f));
    }
    void useCapture() { position_=capturedPosition_; yaw_=capturedYaw_; pitch_=std::clamp(capturedPitch_,-89.f,89.f); }
};
}
int main(int argc,char** argv) {
    if (argc<2) {
        std::cerr<<"Usage: aldente <capture.ald|--demo|--session STATUS_FILE> [--no-mips] [--vsync] [--legacy-lighting] [--no-lightmaps] [--live] [--live-port PORT] [--no-live-kart] [--no-live-objects] [--no-live-skins]\n";
        return 2;
    }
    const bool sessionMode=std::string_view(argv[1])=="--session";
    if (sessionMode && argc<3) { std::cerr<<"Missing session status file\n"; return 2; }
    const std::filesystem::path statusFile=sessionMode?argv[2]:"";
    bool enableMipmaps = true;
    bool enableVsync = false;
    bool legacyLighting = false, noLightmaps = false;
    bool liveMode = sessionMode, liveKart = true, liveObjects = true, liveSkins = true;
    uint16_t livePort = 42173;
    for (int i=sessionMode?3:2; i<argc; ++i) {
        const std::string_view option(argv[i]);
        if (option == "--no-mips") enableMipmaps = false;
        else if (option == "--vsync") enableVsync = true;
        else if (option == "--legacy-lighting") legacyLighting = true;
        else if (option == "--no-lightmaps") noLightmaps = true;
        else if (option == "--live") liveMode = true;
        else if (option == "--no-live-kart") liveKart = false;
        else if (option == "--no-live-objects") liveObjects = false;
        else if (option == "--no-live-skins") liveSkins = false;
        else if (option == "--live-port") {
            if (++i>=argc) { std::cerr<<"Missing --live-port value\n"; return 2; }
            std::string_view value(argv[i]); unsigned port=0;
            auto [end,error]=std::from_chars(value.data(),value.data()+value.size(),port);
            if (error!=std::errc{} || end!=value.data()+value.size() || port==0 || port>65535) {
                std::cerr<<"Invalid UDP port\n"; return 2;
            }
            livePort=static_cast<uint16_t>(port);
        }
        else {
            std::cerr << "Unknown option: " << option << '\n';
            return 2;
        }
    }
    using Clock=std::chrono::steady_clock;
    GLFWwindow* window=nullptr;
    try {
        if (!glfwInit()) throw std::runtime_error("GLFW initialization failed; check your graphical session");
        if (!glfwVulkanSupported()) throw std::runtime_error("GLFW cannot find a Vulkan loader/driver");
        glfwWindowHint(GLFW_CLIENT_API,GLFW_NO_API);
        window=glfwCreateWindow(1280,720,"Al Dente 0.0.5 | Waiting for scene",nullptr,nullptr);
        if (!window) throw std::runtime_error("Could not create window");
        std::optional<aldente::SessionStatus> failedScene;
        aldente::InputForward input(sessionMode?statusFile.parent_path()/"input.txt":std::filesystem::path{});
        aldente::UiFeed uiFeed(sessionMode?statusFile.parent_path()/"ui.rgba":std::filesystem::path{});
        bool interfaceEnabled=false, f6WasDown=false;
        std::unique_ptr<aldente::Renderer> menuRenderer;
        auto pollInterface=[&](double now) {
            bool down=glfwGetKey(window,GLFW_KEY_F6)==GLFW_PRESS;
            if(sessionMode && down && !f6WasDown) {
                interfaceEnabled=!interfaceEnabled;
                std::cout<<"Interface forwarding: "<<(interfaceEnabled?"enabled":"disabled")<<'\n';
            }
            f6WasDown=down;
            if(interfaceEnabled) uiFeed.poll(now);
        };
        auto quitPressed=[&]() {
            return glfwGetKey(window,GLFW_KEY_F10)==GLFW_PRESS ||
                (!interfaceEnabled && glfwGetKey(window,GLFW_KEY_ESCAPE)==GLFW_PRESS);
        };
        while (!glfwWindowShouldClose(window)) {
            auto status=sessionMode?aldente::readSessionStatus(statusFile):aldente::SessionStatus{"ready",argv[1]};
            if (sessionMode && (!status.ready() || (failedScene && *failedScene==status))) {
                std::string title="Al Dente 0.0.5 | "+(failedScene && *failedScene==status?"Scene load failed; awaiting next capture":status.detail);
                glfwWaitEventsTimeout(.01);
                const double now=glfwGetTime();
                pollInterface(now);
                input.tick(window,interfaceEnabled,now);
                if(interfaceEnabled) {
                    const auto* ui=uiFeed.frame();
                    if(ui && !ui->keyed) {
                        try {
                            if(!menuRenderer) {
                                menuRenderer=std::make_unique<aldente::Renderer>();
                                const auto demo=aldente::demoScene();
                                menuRenderer->initialize(window,demo,false,true);
                            }
                            menuRenderer->draw(glm::mat4(1.f),nullptr,nullptr,ui,true);
                            title+=" | UI mirror";
                        } catch(const std::exception& e) {
                            std::cerr<<"Menu preview disabled: "<<e.what()<<'\n';
                            menuRenderer.reset(); interfaceEnabled=false; input.release();
                        }
                    } else {
                        if(menuRenderer) menuRenderer->draw(glm::mat4(1.f),nullptr,nullptr,nullptr,true);
                        title+=" | waiting for UI";
                    }
                } else { menuRenderer.reset(); title+=" | F6: interface preview"; }
                glfwSetWindowTitle(window,title.c_str());
                if (quitPressed()) glfwSetWindowShouldClose(window,GLFW_TRUE);
                continue;
            }
            menuRenderer.reset(); // release the preview surface before loading the race
            const std::string capture=status.detail;
            const auto startup=Clock::now();
            glfwSetWindowTitle(window,"Al Dente 0.0.5 | Loading GPU resources");
            glfwPollEvents();
            try {
                auto scene=capture=="--demo"?aldente::demoScene():aldente::loadScene(capture);
                if (legacyLighting) scene.lighting.direction[3]=0;
                if (legacyLighting || noLightmaps)
                    for (auto& draw:scene.materials.draws) draw.lightmap=0;
                std::optional<aldente::LiveCapture> liveCapture;
                std::optional<aldente::ObjectCapture> objectCapture;
                std::vector<uint32_t> objectDraws;
                std::vector<aldente::SkinRange> skinRanges;
                uint32_t objectCount=0;
                bool legacyPlayer=false;
                if (liveMode) {
                    if (capture=="--demo") throw std::runtime_error("--live requires a fresh game capture");
                    const auto indexCount=static_cast<uint32_t>(scene.indices.size());
                    liveCapture=aldente::loadLiveCapture(capture,indexCount);
                    if(liveObjects) objectCapture=aldente::loadObjectCapture(capture,indexCount,liveCapture->token);
                    if(objectCapture && !objectCapture->ranges.empty()) {
                        objectCount=static_cast<uint32_t>(objectCapture->ranges.size());
                        if(liveSkins) skinRanges=aldente::loadSkinRanges(capture,scene,*objectCapture,liveCapture->token,liveKart);
                        objectDraws=aldente::classifyObjectDraws(scene.materials.draws,*objectCapture,liveKart);
                        std::cout<<"Live objects: "<<objectCount<<" slots; "
                                 <<std::count_if(objectCapture->ranges.begin(),objectCapture->ranges.end(),[](auto& r){return r.count!=0;})
                                 <<" mapped; "<<std::count_if(objectDraws.begin(),objectDraws.end(),[](uint32_t slot){return slot!=0;})<<" draw ranges\n";
                    } else if (liveKart && liveCapture->player) {
                        // 0.0.3 captures keep the original rigid-player fallback.
                        auto playerDraws=aldente::classifyPlayerDraws(scene.materials.draws,*liveCapture);
                        objectDraws.assign(playerDraws.begin(),playerDraws.end());
                        objectCount=1; legacyPlayer=true;
                        std::cout<<"Live player draw ranges (legacy): "<<std::count(playerDraws.begin(),playerDraws.end(),true)<<'\n';
                    } else std::cout<<"Live camera only\n";
                }
                aldente::printScene(scene);
                auto loaded=Clock::now();
                std::cout<<"Scene load: "<<std::chrono::duration<double>(loaded-startup).count()<<" s\n";

                {
                    aldente::Renderer renderer; renderer.initialize(window,scene,enableMipmaps,enableVsync,std::move(objectDraws),objectCount,skinRanges);
                    std::cout<<"GPU setup: "<<std::chrono::duration<double>(Clock::now()-loaded).count()<<" s\n";
                    // Pixel data is needed only during GPU upload. Keep scene bounds and counts.
                    scene.materials.textures.clear();
                    const auto totalTriangles=scene.indices.size()/3;
                    // No CPU-side geometry is needed after upload and bounds calculation.
                    std::vector<aldente::Vertex>().swap(scene.vertices);
                    std::vector<uint32_t>().swap(scene.indices);
                    std::vector<std::array<float,2>>().swap(scene.lightUV);
                    FlyCamera camera(scene);
                    std::unique_ptr<aldente::LiveReceiver> receiver;
                    std::unique_ptr<aldente::SkinReceiver> skinReceiver;
                    glm::mat4 inverseCapturedPlayer(1.f);
                    std::vector<aldente::ObjectState> legacyStates(legacyPlayer?2:1);
                    bool followCamera=liveMode, f3WasDown=false;
                    bool wasConnected=false;
                    aldente::TakeoverLease takeover(statusFile,capture);
                    auto takeoverMode=aldente::TakeoverMode::normal;
                    bool f4WasDown=false, f5WasDown=false;
                    if (liveCapture) {
                        receiver=std::make_unique<aldente::LiveReceiver>(livePort,liveCapture->token,legacyPlayer?0:objectCount);
                        if(!skinRanges.empty()) {
                            const uint16_t skinPort=livePort==65535?1:livePort+1;
                            try { skinReceiver=std::make_unique<aldente::SkinReceiver>(skinPort,liveCapture->token,skinRanges); }
                            catch(const std::exception& e) { std::cerr<<"Skin stream disabled: "<<e.what()<<'\n'; }
                            if(skinReceiver) std::cout<<"Live skin meshes: "<<skinRanges.size()<<"; UDP "<<skinPort<<'\n';
                        }
                        if (liveCapture->player) inverseCapturedPlayer=glm::inverse(poseMatrix(*liveCapture->player));
                        std::cout<<"Waiting for capture-matched UDP on 127.0.0.1:"<<livePort<<" | F3: live/free camera\n";
                    }
                    uint64_t lastAccepted=0, lastObjectUpdates=0, lastSkinUpdates=0;
                    std::optional<uint32_t> playerSequence;
                    if (sessionMode) std::cout<<"F6: input/UI | F5: suppress Unity world | F4: hide Unity after HUD appears | F10: quit\n";
                    std::cout<<"WASD: fly | RMB: look | Q/E: down/up | Shift/Ctrl: faster/slower | Home: overview | C: captured camera | F2: toggle culling | Esc: quit\n";
                    double previous=glfwGetTime(),report=previous,nextSessionPoll=previous; unsigned frames=0; bool f2WasDown=false, firstFrame=true;
                    while (!glfwWindowShouldClose(window)) {
                        glfwPollEvents();
                        double now=glfwGetTime();
                        const bool previousInterface=interfaceEnabled;
                        pollInterface(now);
                        if (quitPressed()) {
                            glfwSetWindowShouldClose(window,GLFW_TRUE); break;
                        }
                        if (sessionMode && now>=nextSessionPoll) {
                            nextSessionPoll=now+.1;
                            if (aldente::readSessionStatus(statusFile)!=status) break;
                        }
                        float dt=float(std::clamp(now-previous,0.,.1)); previous=now;
                        if (receiver) {
                            receiver->poll();
                            if(skinReceiver) skinReceiver->poll();
                            const bool connected=receiver->connected();
                            if (connected!=wasConnected) {
                                std::cout<<(connected?"Live camera connected":"Live stream stale; holding last pose")<<'\n';
                                wasConnected=connected;
                            }
                            bool f3Down=glfwGetKey(window,GLFW_KEY_F3)==GLFW_PRESS;
                            if (f3Down && !f3WasDown) {
                                followCamera=!followCamera;
                                if (!followCamera && receiver->latest()) camera.adopt(receiver->latest()->camera);
                                camera.releaseMouse(window);
                            }
                            f3WasDown=f3Down;
                            const auto& frame=receiver->latest();
                            if (legacyPlayer && liveCapture->player && frame && frame->hasPlayer &&
                                (!playerSequence || *playerSequence!=frame->sequence)) {
                                auto delta=poseMatrix(frame->player)*inverseCapturedPlayer;
                                for(int col=0;col<4;++col) for(int row=0;row<4;++row)
                                    legacyStates[1].matrix[col*4+row]=delta[col][row];
                                playerSequence=frame->sequence;
                            }
                        }
                        const bool following=receiver && followCamera && receiver->latest().has_value();
                        const bool healthy=takeover.available() && following && receiver->connected();
                        const auto* ui=interfaceEnabled?uiFeed.frame():nullptr;
                        // Menus can have a 3D camera and a ready capture too.
                        input.tick(window,interfaceEnabled && (healthy || (ui && ui->menu) || (sessionMode && followCamera)),now);
                        if(previousInterface && !interfaceEnabled && takeoverMode==aldente::TakeoverMode::hide)
                            takeoverMode=aldente::TakeoverMode::normal;
                        bool f4Down=glfwGetKey(window,GLFW_KEY_F4)==GLFW_PRESS;
                        bool f5Down=glfwGetKey(window,GLFW_KEY_F5)==GLFW_PRESS;
                        if (healthy && f4Down && !f4WasDown) {
                            if(takeoverMode==aldente::TakeoverMode::hide) takeoverMode=aldente::TakeoverMode::normal;
                            else if(aldente::canHideUnity(interfaceEnabled,ui && ui->keyed)) takeoverMode=aldente::TakeoverMode::hide;
                            else std::cout<<"Enable F6, test input, then enable F5 and wait for the HUD before hiding Unity.\n";
                        }
                        if (healthy && f5Down && !f5WasDown)
                            takeoverMode=takeoverMode==aldente::TakeoverMode::suppress?aldente::TakeoverMode::normal:aldente::TakeoverMode::suppress;
                        f4WasDown=f4Down; f5WasDown=f5Down;
                        // Fail open. A disconnect or free-camera mode requires a new opt-in.
                        if (!healthy || (takeoverMode==aldente::TakeoverMode::hide && !aldente::canHideUnity(interfaceEnabled,ui && ui->keyed)))
                            takeoverMode=aldente::TakeoverMode::normal;
                        if (takeoverMode==aldente::TakeoverMode::normal) takeover.release();
                        if (!following) camera.update(window,dt);
                        else camera.releaseMouse(window);
                        bool f2Down=glfwGetKey(window,GLFW_KEY_F2)==GLFW_PRESS;
                        if (f2Down && !f2WasDown) {
                            renderer.toggleCulling();
                            std::cout<<"Frustum culling: "<<(renderer.culling()?"on":"off")<<'\n';
                        }
                        f2WasDown=f2Down;
                        const auto viewProjection=following?liveCameraMatrix(*receiver->latest(),renderer.aspect()):camera.matrix(renderer.aspect());
                        const auto* states=receiver?(legacyPlayer?&legacyStates:&receiver->objects()):nullptr;
                        const auto* overlay=ui && (ui->menu || (ui->keyed && takeoverMode!=aldente::TakeoverMode::normal))?ui:nullptr;
                        const bool drew=renderer.draw(viewProjection,states,skinReceiver?&skinReceiver->poses():nullptr,overlay);
                        if (takeoverMode!=aldente::TakeoverMode::normal && drew) {
                            if (!takeover.refresh(takeoverMode,healthy,now)) takeoverMode=aldente::TakeoverMode::normal;
                        } else if (takeoverMode!=aldente::TakeoverMode::normal && !drew) {
                            takeover.release(); takeoverMode=aldente::TakeoverMode::normal;
                        }
                        if (drew) {
                            ++frames;
                            if (firstFrame) {
                                std::cout<<"First frame submitted: "<<std::chrono::duration<double>(Clock::now()-startup).count()<<" s\n";
                                firstFrame=false;
                            }
                        }
                        if (now-report>=1.) {
                            std::string title="Al Dente 0.0.5 | "+std::to_string(int(frames/(now-report)))+" FPS | "+std::to_string(renderer.submittedTriangles())+" / "+std::to_string(totalTriangles)+" triangles";
                            if (receiver) {
                                auto status=receiver->connected()?"LIVE":receiver->latest()?"STALE":"WAIT";
                                auto hz=static_cast<unsigned>((receiver->accepted()-lastAccepted)/(now-report));
                                lastAccepted=receiver->accepted();
                                title+=" | "+std::string(status)+" "+std::to_string(hz)+" Hz";
                                if (receiver->latest()) title+=" | age "+std::to_string(static_cast<unsigned long long>(receiver->ageMs()))+" ms";
                                title+=" | gaps "+std::to_string(receiver->gaps())+" | rejected "+std::to_string(receiver->rejected());
                                if(!legacyPlayer && objectCount) {
                                    auto updates=static_cast<unsigned>((receiver->objectUpdates()-lastObjectUpdates)/(now-report));
                                    lastObjectUpdates=receiver->objectUpdates();
                                    title+=" | objects "+std::to_string(receiver->seenObjects())+"/"+std::to_string(objectCount);
                                    title+=" | "+std::to_string(updates)+" updates/s | obj err "+std::to_string(receiver->objectRejected());
                                }
                                if(skinReceiver) {
                                    const auto updates=skinReceiver->completed();
                                    const auto active=std::count_if(skinReceiver->poses().begin(),skinReceiver->poses().end(),[](const auto& pose){return pose.revision!=0;});
                                    title+=" | skins "+std::to_string(active)+"/"+std::to_string(skinRanges.size())+" "+std::to_string(unsigned((updates-lastSkinUpdates)/(now-report)))+" poses/s err "+std::to_string(skinReceiver->rejected());
                                    lastSkinUpdates=updates;
                                }
                                title+=followCamera?" | follow":" | free";
                            }
                            if (takeoverMode!=aldente::TakeoverMode::normal)
                                title+=" | takeover requested: "+std::string(aldente::takeoverName(takeoverMode));
                            if(interfaceEnabled) title+=overlay?" | UI active":" | input / UI waiting";
                            glfwSetWindowTitle(window,title.c_str()); frames=0; report=now;
                        }
                    }
                    camera.releaseMouse(window);
                } // Destroy the scene's Vulkan resources and UDP receivers before switching.
            failedScene.reset();
            } catch (const std::exception& e) {
                if (!sessionMode) throw;
                std::cerr<<"Session scene failed: "<<e.what()<<'\n';
                failedScene=status;
            }
            if (!sessionMode) break;
        }
        input.release(); menuRenderer.reset();
        glfwDestroyWindow(window); glfwTerminate(); return 0;
    } catch (const std::exception& e) {
        std::cerr<<"Al Dente: "<<e.what()<<'\n'; if (window) glfwDestroyWindow(window); glfwTerminate(); return 1;
    }
}
