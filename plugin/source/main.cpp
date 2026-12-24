#include "GameBuild.hpp"
#include <3ds.h>
#include "BattlePreview.hpp"
#include "Encounter.hpp"
#include <array>
#include <atomic>
#include <CTRPluginFramework.hpp>
#include <arpa/inet.h>
#include <fcntl.h>

#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#include <cstring>
#include <vector>

namespace GameBuild {
battle_versions::Build active = battle_versions::Unknown;
}
namespace CTRPluginFramework {
namespace {
#include "Sizing.inc"
std::string host;
std::string HostFile, connectionFile;
std::vector<u8> staged;
u32 *socBuffer;
unsigned socBufferSize;

// Record only explicit connection attempts so a hardware stall leaves a checkpoint.
void connectionStage(const char *stage) {
    File file;
    if (File::Open(file, connectionFile,
                   File::WRITE | File::CREATE | File::TRUNCATE) == File::SUCCESS)
        file.Write(stage, std::strlen(stage));
}

void freeSocketBuffer(void *buffer, unsigned size) {
    u32 ignored;
    svcControlMemory(&ignored, reinterpret_cast<u32>(buffer), 0, size, MEMOP_FREE, MEMPERM_DONTCARE);
}

Result allocateSocketPages(u32 &address, unsigned size) {
    // Regular MEMOP_ALLOC needs a destination inside the process heap region.
    for (u32 cursor = OS_HEAP_AREA_BEGIN; cursor < OS_HEAP_AREA_END;) {
        MemInfo region{};
        PageInfo page{};
        Result result = svcQueryMemory(&region, &page, cursor);
        if (R_FAILED(result)) return result;
        const u64 end = static_cast<u64>(region.base_addr) + region.size;
        const u32 limit = end < OS_HEAP_AREA_END ? static_cast<u32>(end) : OS_HEAP_AREA_END;
        if (limit <= cursor) break;
        if (region.state == MEMSTATE_FREE && size <= limit - cursor)
            return svcControlMemory(&address, limit - size, 0, size, MEMOP_ALLOC, MEMPERM_READWRITE);
        cursor = limit;
    }
    return MAKERESULT(RL_TEMPORARY, RS_OUTOFRESOURCE, RM_APPLICATION, RD_OUT_OF_MEMORY);
}

bool initializeSockets() {
    if (socBuffer) return true;
    connectionStage("Checking soc:U registration");
    bool registered = false;
    Result result = srvIsServiceRegistered(&registered, "soc:U");
    if (R_FAILED(result) || !registered) {
        MessageBox(Utils::Format("WiFi socket service unavailable (0x%08lX)", static_cast<unsigned long>(result)))();
        return false;
    }
    // The menu can suspend game threads, including the owner of a game heap lock.
    connectionStage("Allocating socket pages");
    u32 address = 0;
    unsigned size = 0x100000;
    result = allocateSocketPages(address, size);
    if (R_FAILED(result)) {
        size = 0x40000;
        result = allocateSocketPages(address, size);
    }
    if (R_FAILED(result)) {
        MessageBox(Utils::Format("Socket page allocation failed: 0x%08lX", static_cast<unsigned long>(result)))();
        return false;
    }
    auto buffer = reinterpret_cast<u32*>(address);
    connectionStage("Initializing soc:U");
    srvSetBlockingPolicy(true);
    result = socInit(buffer,size);
    srvSetBlockingPolicy(false);
    if (R_FAILED(result)) {
        freeSocketBuffer(buffer,size);
        MessageBox(Utils::Format("socInit failed: 0x%08lX", static_cast<unsigned long>(result)))();
        return false;
    }
    socBufferSize = size;
    socBuffer = buffer;
    return true;
}

bool readExact(int fd, void *destination, size_t bytes) {
    auto out = static_cast<u8 *>(destination);
    while (bytes) {
        pollfd event{fd, POLLIN, 0};
        if (poll(&event, 1, 3000) <= 0) return false;
        int count = recv(fd, out, bytes, 0);
        if (count <= 0) return false;
        out += count;
        bytes -= count;
    }
    return true;
}

int socketError() {
    // libctru reports translated SOC errors with a negative errno.
    const int code = errno;
    return code < 0 ? -code : code;
}

int openTcpSocket() {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        int cause = socketError();
        if (cause == ENETDOWN)
            MessageBox("3DS Wi-Fi is offline. In Rosalina > System configuration > Control Wireless connection, select your saved Wi-Fi slot, then retry.")();
        else
            MessageBox(Utils::Format("TCP socket creation failed (%d): %s", cause, std::strerror(cause)))();
    }
    return fd;
}

bool connectPending(int code) {
    // Windows-hosted Azahar maps Winsock's pending connect to EAGAIN.
    return code == EINPROGRESS || code == EAGAIN || code == EWOULDBLOCK;
}

bool receiveSequence(int fd, sockaddr_in &address) {
    if (fcntl(fd, F_SETFL, O_NONBLOCK) < 0) return false;
    if (connect(fd, reinterpret_cast<sockaddr *>(&address), sizeof(address)) < 0) {
        if (!connectPending(socketError())) return false;
        pollfd event{fd, POLLOUT, 0};
        int error = 0;
        socklen_t size = sizeof(error);
        if (poll(&event, 1, 3000) <= 0 ||
            getsockopt(fd, SOL_SOCKET, SO_ERROR, &error, &size) < 0 || error) return false;
    }
    u32 header[2];
    if (!readExact(fd, header, sizeof(header)) || memcmp(header, "BSEQ", 4)) return false;
    u32 bytes = ntohl(header[1]);
    if (bytes < 16 || bytes > Preview::Capacity) return false;
    std::vector<u8> next(bytes);
    if (!readExact(fd, next.data(), bytes) || memcmp(next.data(), "SESD\x03\0\0\0", 8)) return false;
    if (!Preview::timeline(next.data(), bytes, nullptr, false)) return false;
    staged.swap(next);
    return true;
}

bool addressFor(sockaddr_in &address, unsigned port) {
    if (host.empty()) {
        File file;
        if (File::Open(file, HostFile, File::READ) == File::SUCCESS) {
            const auto length = file.GetSize();
            char saved[INET_ADDRSTRLEN]{};
            in_addr parsed{};
            if (length > 0 && length < sizeof(saved) &&
                file.Read(saved, length) == File::SUCCESS &&
                std::strlen(saved) == length && inet_pton(AF_INET, saved, &parsed) == 1)
                host.assign(saved, length);
        }
    }
    std::string entered;
    if (Keyboard("Sequence server IPv4 address").Open(entered, host) < 0) return false;
    address.sin_family = AF_INET;
    address.sin_port = htons(port);
    if (inet_pton(AF_INET, entered.c_str(), &address.sin_addr) != 1) {
        MessageBox("Invalid IPv4 address")();
        return false;
    }
    connectionStage("Saving server address");
    if (entered != host) {
        File file;
        if (File::Open(file, HostFile, File::WRITE | File::CREATE | File::TRUNCATE | File::SYNC) == File::SUCCESS &&
            file.Write(entered.data(), entered.size()) == File::SUCCESS)
            host = entered;
        else
            MessageBox("Could not save IP to SD. Continuing with the entered address.")();
    }
    return initializeSockets();
}

void fetch(MenuEntry *) {
    sockaddr_in address{};
    if (!addressFor(address,4833)) return;
    int fd = openTcpSocket();
    if (fd < 0) return;
    bool received = receiveSequence(fd, address);
    if (fd >= 0) closesocket(fd);
    MessageBox(received ? Utils::Format("Staged %u bytes", unsigned(staged.size())) :
                         "Sequence transfer failed")();
}
bool fixed = true;
int live = -1;
std::array<u8, Preview::Capacity + 12> incoming;
unsigned filled, wanted = 8;
bool connecting;
u64 connectTime;
const char *lastReport, *lastContent;
int lastPause = -1;
PluginMenu *editorLoopOwner = nullptr;
void tickEditor();

void disconnect(bool releasePreview = true, bool exiting = false) {
    if(!exiting)Fit::clear();
    Preview::watch(-1);
    Preview::cancelRestart();
    if (editorLoopOwner) {
        *editorLoopOwner -= tickEditor;
        editorLoopOwner = nullptr;
    }
    if (live >= 0) closesocket(live);
    live = -1;
    filled = 0;
    wanted = 8;
    connecting = false;
    lastReport = lastContent = nullptr;
    lastPause = -1;
    if (releasePreview) Preview::release();
}

MenuEntry *indicatorEntry=nullptr;
bool indicatorEnabled=false;
void setIndicators(bool enabled) {
    Preview::indicators(enabled);
    indicatorEnabled=enabled;
    indicatorEntry->Name()=enabled ? "Battle indicators: on" : "Battle indicators: off";
}
void connectEditor(MenuEntry *) {
    if (live >= 0) { disconnect(); return; }
    Preview::initialize();
    sockaddr_in address{};
    if (!addressFor(address,4834)) return;
    connectionStage("Creating TCP socket");
    live = openTcpSocket();
    if (live < 0) return;
    if (fcntl(live,F_SETFL,O_NONBLOCK) < 0) {
        int cause = socketError();
        disconnect();
        MessageBox(Utils::Format("Setting TCP nonblocking failed: errno %d (%s)",cause,std::strerror(cause)))();
        return;
    }
    connectionStage("Starting nonblocking connection");
    connecting = connect(live,reinterpret_cast<sockaddr*>(&address),sizeof(address)) < 0;
    if (connecting && !connectPending(socketError())) {
        int cause = socketError();
        disconnect();
        MessageBox(Utils::Format("connect to %s:4834 failed (errno %d)",inet_ntoa(address.sin_addr),cause))();
        return;
    }
    connectTime = osGetTime();
    connectionStage("Registering editor callback");
    editorLoopOwner = PluginMenu::GetRunningInstance();
    if (editorLoopOwner) { Fit::start(); *editorLoopOwner += tickEditor; setIndicators(true); }
    else disconnect();
}

bool sendStatus(const char *msg) {
    std::string line(msg);
    line += "\n";
    if (send(live, line.data(), line.size(), 0) == static_cast<int>(line.size())) return true;
    disconnect();
    return false;
}

void tickEditor() {
    if (live < 0) return;
    if (connecting) {
        pollfd event{live,POLLOUT,0};
        int ready = poll(&event,1,0), error = 0;
        socklen_t size = sizeof(error);
        if (!ready && osGetTime()-connectTime < 5000) return;
        if (ready < 0 && socketError() == EINTR) return;
        if (ready <= 0 || getsockopt(live,SOL_SOCKET,SO_ERROR,&error,&size) || error) {
            int cause = ready == 0 ? ETIMEDOUT : (error ? error : socketError());
            disconnect();
            OSD::Notify(Utils::Format("Editor %s:4834 failed (%d)",host.c_str(),cause));
            return;
        }
        connecting = false;
    }
    if (const char *notice=Encounter::result()) if (!sendStatus(notice)) return;
    Preview::continueRestart();
    std::string sheet;
    if(Preview::nextSample(sheet) && !sendStatus(sheet.c_str())) return;
    if(Preview::takeSheet(sheet) && !sendStatus(sheet.c_str())) return;
    int rank = Preview::takeRankReply();
    if (rank != -1) {
        const char* stats[] = {"Attack","Defense","Sp. Attack","Sp. Defense","Speed","Accuracy","Evasion"};
        std::string message;
        if (rank == -8) message = "Ability unavailable for this battler";
        else if (rank == -7) message = "Terrain readback mismatch";
        else if (rank == -6) message = "Weather readback mismatch";
        else if (rank == -4) message = "Move slot is empty or unavailable";
        else if (rank == -5) message = "PP exceeds this move's maximum";
        else if (rank < 0) message = rank == -2 ? "Stats require a local wild battle" : "Party slot is empty or unavailable";
        else {
            int slot = rank >> 24, stat = (rank >> 16) & 255, value = rank & 65535;
            if (stat == 23) message=Utils::Format("%s slot %d: ability ID %d",slot<6?"Player":"Opponent",slot%6+1,value);
            else if (stat == 22) {
                const char* names[]={"Clear","Grassy","Misty","Electric","Psychic"};
                message=std::string("Battle terrain: ")+(value<5 ? names[value] : "Encounter default");
            } else if (stat == 21) {
                const char* weather[]={"Clear","Sun","Rain","Hail","Sandstorm","Heavy rain","Harsh sunlight","Strong winds"};
                message=std::string("Battle weather: ")+weather[value];
            } else if (stat == 20) {
                const char* names[]={"Healthy","Paralysis","Sleep","Freeze","Burn","Poison","Bad poison"};
                message=Utils::Format("%s slot %d: %s",slot<6?"Player":"Opponent",slot%6+1,names[value]);
            } else if (stat >= 12) message = Utils::Format("%s slot %d: move %d %s %d",
                slot<6?"Player":"Opponent",slot%6+1,(stat-12)%4+1,stat>=16?"PP":"ID",value);
            else message = Utils::Format(stat < 7 ? "%s slot %d: %s stage %+d" : "%s slot %d: %s %d",
                slot < 6 ? "Player" : "Opponent", slot % 6 + 1,
                stats[stat < 7 ? stat : stat-7], stat < 7 ? value-6 : value);
        }
        if (!sendStatus(message.c_str())) return;
    }
    const char *content = Preview::contentLimits();
    if (content != lastContent) {
        if (!sendStatus(content)) return;
        lastContent = content;
    }
    const char *report = Preview::status();
    if (report != lastReport) {
        if (!sendStatus(report)) return;
        lastReport = report;
    }
    int paused = Preview::pausedFrame();
    if (paused != lastPause) {
        lastPause = paused;
        if (paused >= 0 && !sendStatus(Utils::Format("Paused at frame %d",paused).c_str())) return;
    }
    int count = recv(live,incoming.data()+filled,wanted-filled,0);
    if (count < 0 && (socketError() == EAGAIN || socketError() == EWOULDBLOCK)) return;
    if (count <= 0) { disconnect(); return; }
    filled += count;
    if (filled != wanted) return;
    unsigned len = ntohl(Preview::word(incoming.data()+4));
    bool inspect = !memcmp(incoming.data(),"BRK",3);
    if (len > Preview::Capacity + (inspect ? 4u : 0u)) { disconnect(); return; }
    if (wanted == 8 && len) { wanted += len; return; }
    bool stock = !memcmp(incoming.data(),"STK",3);
    bool edit = !memcmp(incoming.data(),"EDT",3);
    if(!memcmp(incoming.data(),"MOTN",4) && len==4){
        auto msg=Preview::motion(ntohl(Preview::word(incoming.data()+8)));
        if(msg){sendStatus(msg);}else sendStatus(Utils::Format("MOTION %u",Preview::motionState()).c_str());
    }else
    if (!memcmp(incoming.data(),"SIZE",4)) {sendStatus(Fit::command(incoming.data()+8,len).c_str());}
    else if (!memcmp(incoming.data(),"DBL1",4) && !len) {
        sendStatus(Encounter::arm());
    } else if (!memcmp(incoming.data(),"SAVE",4) && !len) {
        lastReport=nullptr;
        sendStatus(Preview::requestOpponent() ? "Reading wild opponent at Fight menu" : "Open plugin menu in a wild single battle first");
    } else if (!memcmp(incoming.data(),"RMCH",4) && !len) {
        sendStatus(Encounter::startRematch());
    } else if (!memcmp(incoming.data(),"NEWB",4) && len==4) {
        sendStatus(Preview::newEncounter(ntohl(Preview::word(incoming.data()+8))) ? "Waiting for battle setup" : "Open Preview status in the field or at the Fight menu");
    } else if (!memcmp(incoming.data(),"SFXP",4) && len==4) {
        sendStatus(Preview::playStatus(ntohl(Preview::word(incoming.data()+8))) ? "Waiting for status preview" : "Preview unavailable or busy");
    } else if (!memcmp(incoming.data(),"TRAC",4) && len==4) {
        auto pair=ntohl(Preview::word(incoming.data()+8));
        sendStatus(Preview::watch(pair==36 ? -1 : int(pair)) ? (pair==36 ? "Trace stopped" : "Trace armed") : "Trace unavailable");
    } else if (!memcmp(incoming.data(),"MODL",4) && len==4) {

        if(!Preview::requestModel(ntohl(Preview::word(incoming.data()+8)))) sendStatus("Model unavailable, busy or invalid form");
        else lastReport=nullptr;
    } else if (!memcmp(incoming.data(),"SHEE",4) && len==4) {
        if(!Preview::requestSheet(ntohl(Preview::word(incoming.data()+8)))) sendStatus("Battler sheet unavailable at this menu");
    } else if (!memcmp(incoming.data(),"WILD",4) && !len) {
        sendStatus(Encounter::startWild());
    } else if (!memcmp(incoming.data(),"ANGL",4) && len==4) {
        auto pose=ntohl(Preview::word(incoming.data()+8));
        sendStatus(Preview::setAngle(pose) ? ((pose&15)>=8 ? "Battlefield camera locked" : "Opponent camera locked") : "Camera unavailable outside battle");
    } else if ((!memcmp(incoming.data(),"CAM1",4) || !memcmp(incoming.data(),"CAM0",4)) && !len) {
        bool lock = incoming[3]=='1';
        sendStatus(Preview::setMenuCamera(lock) ? (lock ? "Fight-menu camera lock enabled" : "Idle shots allowed at next camera start") : "Open the plugin menu during battle first");
    } else if ((!memcmp(incoming.data(),"RANK",4) || !memcmp(incoming.data(),"STAT",4)) && len==4) {
        unsigned payload = ntohl(Preview::word(incoming.data()+8));
        if (incoming[0]=='R') {
            unsigned value = payload & 255;
            payload = (payload >> 16) >= 12 || ((payload >> 8) & 255) >= 7 ? UINT32_MAX :
                ((payload & 0xffff00) << 8) | (value == 255 ? 65535 : value);
        }
        sendStatus(Preview::requestStat(payload) ? "Waiting for Fight menu" : "Stat request unavailable");
    } else if (!memcmp(incoming.data(),"WTHR",4) && len==4) {
        sendStatus(Encounter::armWeather(ntohl(Preview::word(incoming.data()+8))));
    } else if (!memcmp(incoming.data(),"DBL0",4) && !len) {
        Preview::cancelRestart();Encounter::cancel();sendStatus("Next encounter overrides cancelled");
    } else if (!memcmp(incoming.data(),"PARK",4) && !len) {
        if (Preview::pausedFrame() >= 0) {
            if (sendStatus("Checkpoint ready")) disconnect(false);
            return;
        }
        sendStatus("Pause the preview before making a checkpoint");
    } else if (!memcmp(incoming.data(),"EXIT",4) && !len) {
        Preview::release();
        sendStatus("Resume requested");
    } else if (inspect && len > 4) {
        u32 target = ntohl(Preview::word(incoming.data()+8));
        bool ok = target <= INT32_MAX && Preview::queue(incoming.data()+12,len-4,incoming[3]=='F',int(target));
        sendStatus(ok ? "Queued" : "Rejected: preview busy or invalid");
    } else if (!memcmp(incoming.data(),"STOP",4) && len == 4) {
        u32 target = ntohl(Preview::word(incoming.data()+8));
        if (target > INT32_MAX || !Preview::setStop(int(target))) sendStatus("No active preview");
        else lastPause = -1;
    } else if (!memcmp(incoming.data(),"NEXT",4) && !len) {
        if (Preview::pausedFrame()<0 || !Preview::setStop(-2)) sendStatus("Pause the preview first");
        else lastPause = -1;
    } else if (!memcmp(incoming.data(),"PLAY",4) && !len) {
        sendStatus(Preview::setStop(-1) ? "Playing" : "No active preview");
    } else if ((stock && !len) || (edit && len)) {
        bool accepted = Preview::queue(incoming.data()+8,len,incoming[3]=='F');
        sendStatus(accepted ? "Queued" : "Rejected: busy, unsupported sequence or no battle");
    } else { disconnect(); return; }
    filled = 0;
    wanted = 8;
}

void stockReplay(MenuEntry *) {
    Preview::initialize();
    if (!Preview::queue(nullptr,0,fixed)) MessageBox(Preview::status())();
}
void editReplay(MenuEntry *) {
    Preview::initialize();
    if (staged.empty()) MessageBox("Fetch a sequence first")();
    else if (!Preview::queue(staged.data(),staged.size(),fixed)) MessageBox(Preview::status())();
}
void camera(MenuEntry *entry) {
    fixed = !fixed;
    entry->Name() = fixed ? "Camera: fixed" : "Camera: move";
}
void indicators(MenuEntry *) {
    setIndicators(!indicatorEnabled);
    if(indicatorEnabled) MessageBox(Preview::status())();
}
void resume(MenuEntry *) { Preview::release(); }
void status(MenuEntry *) { Preview::initialize(); MessageBox(Preview::status())(); }

}

void PatchProcess(FwkSettings &settings) {
    settings.WaitTimeToBoot = Time::Zero;
    settings.TryLoadSDSounds = false;
}

void OnProcessExit() {
    disconnect(true,true);
    Encounter::shutdown();
    if(Fit::enabled){Fit::hook.Disable();Fit::viewerHook.Disable();}
    Preview::shutdown();
    if (socBuffer && R_SUCCEEDED(socExit())) {
        freeSocketBuffer(socBuffer,socBufferSize);
        socBuffer = nullptr;
    }
}

int main() {
    const auto title = Process::GetTitleID();
    GameBuild::active = battle_versions::identify(title, Process::GetVersion(), [](unsigned address, unsigned expected) {
        u32 word;
        return Process::Read32(address, word) && word == expected;
    });
    if (GameBuild::active == battle_versions::Unknown) {
        MessageBox("Sequence Preview requires Ultra Sun or Ultra Moon 1.0 or 1.2 with matching battle code.")();
        return 0;
    }
    const std::string folder = title == battle_versions::sunTitle
        ? "/luma/plugins/00040000001B5000/" : "/luma/plugins/00040000001B5100/";
    HostFile = folder + "SequencePreview-ip.txt";
    connectionFile = folder + "SequencePreview-connect.txt";
    Fit::path = folder + "StudioFit.bin";
    // CTRPF keeps menu state until process exit. Destroying it after Run can fault during app switching.
    PluginMenu &menu = *new PluginMenu("USUM Sequence Preview", 0, 2, 41, "Ultra Sun and Ultra Moon 1.0 / 1.2 battle preview, sizing and motion controls");
    menu += new MenuEntry("Fetch edited sequence", nullptr, fetch);
    menu += new MenuEntry("Connect / disconnect PC editor", nullptr, connectEditor);
    menu += new MenuEntry("Replay stock Tackle", nullptr, stockReplay);
    menu += new MenuEntry("Replay edited sequence", nullptr, editReplay);
    menu += new MenuEntry("Camera: fixed", nullptr, camera);
    menu += new MenuEntry("Resume battle", nullptr, resume);
    menu += new MenuEntry("Preview status", nullptr, status);
    indicatorEntry=new MenuEntry("Battle indicators: off", nullptr, indicators);
    menu += indicatorEntry;
    Fit::load();
    menu.SynchronizeWithFrame(true);
    menu.Run();
    Preview::stopIndicators();
    disconnect();
    return 0;
}
}
