#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "pa_p2p_sync.h"
#include "pa_mod_context.h"
#include "pa_rooms.h"
#include <atomic>
#include <cstring>
#include <string>

namespace pa::p2p {

namespace {

// C# ClientEventId enum values from Recreate.PartyAnimals.dll
constexpr int32_t kClientEventRoomSceneLoadBegin = 5;

// C# ServerEventId enum values from Recreate.PartyAnimals.dll
constexpr int32_t kServerEventAddLocalCharacter = 5;
constexpr int32_t kServerEventAddAi = 7;
constexpr int32_t kServerEventRemoveGamer = 9;
constexpr int32_t kServerEventRemoveAllAccountGamer = 10;
constexpr int32_t kServerEventCloseSeat = 12;
constexpr int32_t kServerEventOpenSeat = 13;
constexpr int32_t kServerEventChangeRoomIndex = 16;
constexpr int32_t kServerEventGameSceneLoadDone = 21;

using fn_JoinRoomAsHost_t = void (*)(void* self, void* roomInfo, void* method);
using fn_ConnectByTraversal_t = void* (*)(void* hiddenRet, void* self, void* roomInfo, void* token, void* method);
using fn_BoltStartDone_t = void (*)(void* self, void* method);
using fn_CreateNewGamerInfo_t = void* (*)(void* self, void* accountIdStr, int32_t localId, int32_t indexInRoom, void* method);
using fn_BoltConnectionCb_t = void (*)(void* self, void* boltConnection, void* method);
using fn_SceneLoadLocalDone_t = void (*)(void* self, void* mapStr, void* method);
using fn_ServerManagerHandleEvent_t = void (*)(void* self, int32_t eventId, void* eventTemplate, void* method);
using fn_SceneHelperBoltLoadScene_t = void (*)(void* sceneNameStr, void* method);
using fn_SendServerToSpecial_t = void (*)(int32_t eventId, void* clientIdStr, void* msgStr, void* method);
using fn_SendServerToAll_t = void (*)(int32_t eventId, void* msgStr, void* method);
using fn_ServerAgentAddGamer_t = void* (*)(void* hiddenRet, void* self, void* gamer, uint8_t checkSessionId, void* method);
using fn_ServerAgentRemoveGamer_t = void (*)(void* self, void* accountIdStr, void* sessionIdsList, uint8_t clearPlayerSession, void* method);
using fn_ServerAgentVoid_t = void (*)(void* self, void* method);
using fn_ServerAgentCreatePs_t = void* (*)(void* self, void* accountIdStr, void* method);
using fn_ServerAgentUpdateProp_t = uint8_t (*)(void* self, void* newGameProp, uint8_t isFirst, void* method);
using fn_BaseLoopVoid_t = void (*)(void* self, void* method);
using fn_LogError_t = void (*)(void* message, void* method);

fn_JoinRoomAsHost_t g_origJoinRoomAsHost = nullptr;
fn_ConnectByTraversal_t g_origConnectByTraversal = nullptr;
fn_BoltStartDone_t g_origServerBoltStartDone = nullptr;
fn_CreateNewGamerInfo_t g_origCreateNewGamerInfo = nullptr;
fn_BoltConnectionCb_t g_origServerConnected = nullptr;
fn_BoltConnectionCb_t g_origServerDisconnected = nullptr;
fn_SceneLoadLocalDone_t g_origSceneLoadLocalDone = nullptr;
fn_BoltConnectionCb_t g_origSceneLoadRemoteDone = nullptr;
fn_ServerManagerHandleEvent_t g_origServerHandleEvent = nullptr;
fn_SceneHelperBoltLoadScene_t g_origBoltLoadScene = nullptr;
fn_SendServerToSpecial_t g_origSendServerToSpecial = nullptr;
fn_SendServerToAll_t g_origSendServerToAll = nullptr;
fn_ServerAgentAddGamer_t g_origServerAgentAddGamer = nullptr;
fn_ServerAgentRemoveGamer_t g_origServerAgentRemoveGamer = nullptr;
fn_ServerAgentVoid_t g_origServerAgentEndServer = nullptr;
fn_ServerAgentCreatePs_t g_origServerAgentCreatePs = nullptr;
fn_ServerAgentUpdateProp_t g_origServerAgentUpdateProp = nullptr;
fn_BaseLoopVoid_t g_origBaseLoopChangeScene = nullptr;
fn_LogError_t g_origLogError = nullptr;

void* g_pendingHostProperty = nullptr;
uint32_t g_pendingHostPropertyHandle = 0;

bool ReadIniBoolLocal(const char* section, const char* key, bool defaultValue) {
    char dir[MAX_PATH] = {};
    if (!Backend() || !Backend()->GetExeDir(dir, sizeof(dir))) return defaultValue;
    std::string ini = std::string(dir) + "\\ReFix.ini";
    char val[32] = {};
    GetPrivateProfileStringA(section, key, defaultValue ? "true" : "false", val, sizeof(val), ini.c_str());
    return (_stricmp(val, "true") == 0 || strcmp(val, "1") == 0 || _stricmp(val, "yes") == 0);
}

std::string ReadStr(void* sObj) {
    auto* rt = Il2cpp();
    if (!rt || !sObj) return {};
    char buf[512] = {};
    return rt->StringToUtf8(sObj, buf, sizeof(buf)) ? std::string(buf) : std::string();
}

void* GetStaticSingleton(const char* ns, const char* cls) {
    auto* rt = Il2cpp();
    if (!rt) return nullptr;
    if (void* inst = AutoSingleton(ns, cls)) return inst;
    void* k = rt->FindClass(ns, cls);
    if (!k) return nullptr;
    if (void* mg = rt->FindMethod(k, "get_singleton", 0)) {
        void* exc = nullptr;
        void* res = rt->InvokeMethod(mg, nullptr, nullptr, &exc);
        if (res && !exc) return res;
    }
    void* val = nullptr;
    for (const char* f : { "singleton", "s_Singleton" }) {
        if (rt->GetStaticField(k, f, &val) && val) return val;
    }
    return rt->FindFirstObjectOfType(ns, cls);
}

bool IsHybridActive() {
    auto* rt = Il2cpp();
    if (!rt) return false;
    bool val = false;
    if (void* kSgi = rt->FindClass("", "StaticGameInfo")) {
        if (rt->InvokeStaticBoolGetter(kSgi, "get_isServerClientHybrid", &val)) return val;
    }
    return false;
}

bool IsServerActive() {
    auto* rt = Il2cpp();
    if (!rt) return false;
    bool val = false;
    if (void* kSgiAot = rt->FindClass("Recreate", "StaticGameInfoAot")) {
        if (rt->InvokeStaticBoolGetter(kSgiAot, "get_isServer", &val)) return val;
    }
    return false;
}

bool IsBoltRunningAndServer() {
    auto* rt = Il2cpp();
    if (!rt) return false;
    void* kBolt = rt->FindClass("Bolt", "BoltNetwork");
    if (!kBolt) kBolt = rt->FindClass("", "BoltNetwork");
    if (!kBolt) return false;
    bool running = false, server = false;
    return rt->InvokeStaticBoolGetter(kBolt, "get_isRunning", &running) && running &&
           rt->InvokeStaticBoolGetter(kBolt, "get_isServer", &server) && server;
}

bool IsBoltRunning() {
    auto* rt = Il2cpp();
    if (!rt) return false;
    void* kBolt = rt->FindClass("Bolt", "BoltNetwork");
    if (!kBolt) kBolt = rt->FindClass("", "BoltNetwork");
    if (!kBolt) return false;
    bool running = false;
    return rt->InvokeStaticBoolGetter(kBolt, "get_isRunning", &running) && running;
}

bool IsP2PRoomServerAgent(void* self) {
    auto* rt = Il2cpp();
    if (!rt || !self) return false;
    void* kP2pSa = rt->FindClass("Recreate.Scripts.Network.P2PRoom", "P2PRoomServerAgent");
    return kP2pSa && rt->GetObjectClass(self) == kP2pSa;
}

void LoadSceneViaBolt(void* sceneNameStr, const char* tag) {
    auto* rt = Il2cpp();
    if (!rt || !sceneNameStr) return;
    std::string sceneUtf8 = ReadStr(sceneNameStr);
    if (sceneUtf8.empty()) return;

    void* kBolt = rt->FindClass("Bolt", "BoltNetwork");
    if (!kBolt) kBolt = rt->FindClass("", "BoltNetwork");
    void* mLoad = kBolt ? rt->FindMethod(kBolt, "LoadScene", 1) : nullptr;
    if (!mLoad) {
        PaLog("[PA-P2P] %s: BoltNetwork.LoadScene not found for '%s'", tag, sceneUtf8.c_str());
        return;
    }
    void* args[1] = { sceneNameStr };
    void* exc = nullptr;
    rt->InvokeMethod(mLoad, nullptr, args, &exc);
    PaLog("[PA-P2P] %s: BoltNetwork.LoadScene('%s') exc=%p", tag, sceneUtf8.c_str(), exc);
}

void AttachPendingHostPropertyToServerAgent() {
    auto* rt = Il2cpp();
    if (!rt || !g_pendingHostProperty) return;
    void* sa = GetStaticSingleton("Recreate.Scripts.Network.OrchestratorAgent", "ServerAgent");
    if (!sa) return;
    rt->CallMethodWithObject(sa, "set_heoGameProperty", g_pendingHostProperty);
    bool t = true;
    rt->SetField(sa, "roomPropInitSuc", &t);
    PaLog("[PA-P2P] Attached pending HeoGameProperty to ServerAgent=%p", sa);
}

void EnsureGamerInfoManagerNetworkEntity() {
    auto* rt = Il2cpp();
    if (!rt) return;
    void* gim = GetStaticSingleton("", "GamerInfoManager");
    if (!gim) return;
    void* go = rt->CallObjectGetter(gim, "get_gameObject");
    if (!go) return;

    void* kType = rt->FindClass("System", "Type");
    void* mGetType = kType ? rt->FindMethod(kType, "GetType", 1) : nullptr;
    void* kNe = rt->FindClass("", "GamerInfoManagerNetworkEntity");
    if (!kNe || !mGetType) return;

    void* exc = nullptr;
    void* tArgs[1] = { rt->NewString("GamerInfoManagerNetworkEntity, Recreate.PartyAnimals") };
    void* neType = rt->InvokeMethod(mGetType, nullptr, tArgs, &exc);
    if (!neType || exc) return;

    void* kGo = rt->GetObjectClass(go);
    void* mGetComp = kGo ? rt->FindMethod(kGo, "GetComponent", 1) : nullptr;
    void* existing = nullptr;
    if (mGetComp) {
        void* gArgs[1] = { neType };
        existing = rt->InvokeMethod(mGetComp, go, gArgs, &exc);
    }
    if (!existing) {
        if (void* mAddComp = kGo ? rt->FindMethod(kGo, "AddComponent", 1) : nullptr) {
            void* aArgs[1] = { neType };
            existing = rt->InvokeMethod(mAddComp, go, aArgs, &exc);
            PaLog("[PA-P2P] Added GamerInfoManagerNetworkEntity=%p exc=%p", existing, exc);
        }
    }
    bool owner = true;
    rt->CallMethodWithObject(gim, "set_isSelfOwner", nullptr);
    if (void* mSetOwner = rt->FindMethod(rt->GetObjectClass(gim), "set_isSelfOwner", 1)) {
        void* oArgs[1] = { &owner };
        rt->InvokeMethod(mSetOwner, gim, oArgs, &exc);
    }
}

void* BuildBoxedPaConnection(void* boltConnection) {
    auto* rt = Il2cpp();
    if (!rt || !boltConnection) return nullptr;
    void* kPaConn = rt->FindClass("Recreate.Scripts.Network", "PaConnection");
    if (!kPaConn) return nullptr;
    void* boxed = rt->AllocObject(kPaConn);
    if (!boxed) return nullptr;
    void* mCtor = rt->FindMethod(kPaConn, ".ctor", 1);
    if (mCtor) {
        void* exc = nullptr;
        void* args[1] = { boltConnection };
        rt->InvokeMethod(mCtor, rt->UnboxObject(boxed), args, &exc);
        if (exc) {
            PaLog("[PA-P2P] PaConnection..ctor threw exc=%p", exc);
            return nullptr;
        }
    } else {
        rt->SetFieldReference(boxed, "<boltConnection>k__BackingField", boltConnection);
    }
    return boxed;
}

std::string GetConnectionPlayerId(void* boltConnection, void** outToken = nullptr) {
    auto* rt = Il2cpp();
    if (!rt || !boltConnection) return {};
    void* token = rt->CallObjectGetter(boltConnection, "get_AcceptToken");
    if (!token) token = rt->CallObjectGetter(boltConnection, "get_ConnectToken");
    if (outToken) *outToken = token;
    if (!token) return {};
    void* pidObj = nullptr;
    if (rt->GetField(token, "playerId", &pidObj) && pidObj) {
        return ReadStr(pidObj);
    }
    return {};
}

void RegisterClientGamersOnProperty(void* token, const std::string& playerId) {
    auto* rt = Il2cpp();
    if (!rt || !token || playerId.empty()) return;
    void* nim = GetStaticSingleton("Network", "NetworkInfoManager");
    if (!nim) nim = GetStaticSingleton("", "NetworkInfoManager");
    void* prop = nim ? rt->CallObjectGetter(nim, "get_heoGameProperty") : nullptr;
    if (!prop) {
        void* sa = GetStaticSingleton("Recreate.Scripts.Network.OrchestratorAgent", "ServerAgent");
        prop = sa ? rt->CallObjectGetter(sa, "get_heoGameProperty") : nullptr;
    }
    if (!prop) return;

    void* sessionsArr = nullptr;
    void* localIdsArr = nullptr;
    void* roomIndicesArr = nullptr;
    rt->GetField(token, "sessionId", &sessionsArr);
    rt->GetField(token, "localId", &localIdsArr);
    rt->GetField(token, "indexInRoom", &roomIndicesArr);

    void* sessions[4] = {};
    size_t sessCount = 0;
    if (sessionsArr) rt->ReadObjectArray(sessionsArr, sessions, 4, &sessCount);

    void* kHeoGamer = rt->FindClass("Network", "HeoGamer");
    if (!kHeoGamer) kHeoGamer = rt->FindClass("", "HeoGamer");
    void* mCtor = kHeoGamer ? rt->FindMethod(kHeoGamer, ".ctor", 2) : nullptr;
    void* mAddGamer = rt->FindMethod(rt->GetObjectClass(prop), "AddGamer", 1);
    if (!kHeoGamer || !mCtor || !mAddGamer) return;

    void* pidStr = rt->NewString(playerId.c_str());
    bool anySession = false;
    for (int i = 0; i < 4; ++i) {
        std::string sess = (i < static_cast<int>(sessCount) && sessions[i]) ? ReadStr(sessions[i]) : "";
        if (sess.empty()) {
            if (i == 0 && !anySession) sess = "refix_sess_" + playerId;
            else break;
        }
        anySession = true;
        int32_t lid = i;
        if (localIdsArr) {
            // Skip the 4-pointer Il2CppArray header to read raw int32 elements.
            int32_t* ints = reinterpret_cast<int32_t*>(reinterpret_cast<uintptr_t>(localIdsArr) + sizeof(void*) * 4);
            lid = ints[i] >= 0 ? ints[i] : i;
        }
        int32_t ridx = 0;
        if (roomIndicesArr) {
            int32_t* ints = reinterpret_cast<int32_t*>(reinterpret_cast<uintptr_t>(roomIndicesArr) + sizeof(void*) * 4);
            ridx = ints[i];
        }
        void* gamer = rt->AllocObject(kHeoGamer);
        if (!gamer) continue;
        void* exc = nullptr;
        void* cArgs[2] = { pidStr, &lid };
        rt->InvokeMethod(mCtor, gamer, cArgs, &exc);
        if (exc) continue;
        rt->SetFieldReference(gamer, "sessionId", rt->NewString(sess.c_str()));
        rt->SetField(gamer, "roomIndex", &ridx);
        void* aArgs[1] = { gamer };
        rt->InvokeMethod(mAddGamer, prop, aArgs, &exc);
        if (sessions[i] == nullptr && sessionsArr) {
            void** elem = reinterpret_cast<void**>(reinterpret_cast<uintptr_t>(sessionsArr) + sizeof(void*) * 4);
            elem[0] = rt->NewString(sess.c_str());
        }
    }
}

void ScopeEntityToAllOrConnection(void* entityObj, void* boltConnection) {
    auto* rt = Il2cpp();
    if (!rt || !entityObj) return;
    void* kComp = rt->GetObjectClass(entityObj);
    void* boltEntity = entityObj;
    void* mGetComp = kComp ? rt->FindMethod(kComp, "GetComponent", 1) : nullptr;
    void* kBoltEntity = rt->FindClass("Bolt", "BoltEntity");
    if (!kBoltEntity) kBoltEntity = rt->FindClass("", "BoltEntity");
    if (kBoltEntity && rt->GetObjectClass(entityObj) != kBoltEntity && mGetComp) {
        if (void* kType = rt->FindClass("System", "Type")) {
            if (void* mGetType = rt->FindMethod(kType, "GetType", 1)) {
                void* exc = nullptr;
                void* tArg[1] = { rt->NewString("Bolt.BoltEntity, bolt") };
                void* ty = rt->InvokeMethod(mGetType, nullptr, tArg, &exc);
                if (ty && !exc) {
                    void* gArg[1] = { ty };
                    void* found = rt->InvokeMethod(mGetComp, entityObj, gArg, &exc);
                    if (found) boltEntity = found;
                }
            }
        }
    }
    if (!boltEntity) return;
    bool attached = (ReadBoolGetter(boltEntity, "get_isAttached") == 1);
    if (!attached) return;

    void* exc = nullptr;
    if (boltConnection) {
        if (void* mScope = rt->FindMethod(rt->GetObjectClass(boltEntity), "SetScope", 2)) {
            bool on = true;
            void* args[2] = { boltConnection, &on };
            rt->InvokeMethod(mScope, boltEntity, args, &exc);
        }
    } else {
        if (void* mScopeAll = rt->FindMethod(rt->GetObjectClass(boltEntity), "SetScopeAll", 1)) {
            bool on = true;
            void* args[1] = { &on };
            rt->InvokeMethod(mScopeAll, boltEntity, args, &exc);
        }
    }
}

void IterateCallbackUtility(void* utilityObj, const char* cbMethodSuffix, int argc, void** params) {
    auto* rt = Il2cpp();
    if (!rt || !utilityObj) return;
    void* exc = nullptr;
    if (void* mPre = rt->FindMethod(rt->GetObjectClass(utilityObj), "PreInvoke", 0)) {
        rt->InvokeMethod(mPre, utilityObj, nullptr, &exc);
    }
    if (void* col = rt->CallObjectGetter(utilityObj, "get_callbacks")) {
        if (void* iter = rt->CallObjectGetter(col, "GetEnumerator")) {
            void* kIter = rt->GetObjectClass(iter);
            void* mMoveNext = kIter ? rt->FindMethod(kIter, "MoveNext", 0) : nullptr;
            void* mCurrent = kIter ? rt->FindMethod(kIter, "get_Current", 0) : nullptr;
            if (mMoveNext && mCurrent) {
                for (int guard = 0; guard < 128; ++guard) {
                    void* boxedBool = rt->InvokeMethod(mMoveNext, iter, nullptr, &exc);
                    if (exc || !boxedBool) break;
                    bool hasMore = *static_cast<uint8_t*>(rt->UnboxObject(boxedBool)) != 0;
                    if (!hasMore) break;
                    void* cb = rt->InvokeMethod(mCurrent, iter, nullptr, &exc);
                    if (!cb || exc) continue;
                    void* mCb = rt->FindMethod(rt->GetObjectClass(cb), cbMethodSuffix, argc);
                    if (!mCb) mCb = rt->FindMethodBySuffix(rt->GetObjectClass(cb), cbMethodSuffix, argc);
                    if (mCb) rt->InvokeMethod(mCb, cb, params, &exc);
                }
            }
            if (void* mDisp = kIter ? rt->FindMethod(kIter, "Dispose", 0) : nullptr) {
                rt->InvokeMethod(mDisp, iter, nullptr, &exc);
            }
        }
    }
    if (void* mPost = rt->FindMethod(rt->GetObjectClass(utilityObj), "PostInvoke", 0)) {
        rt->InvokeMethod(mPost, utilityObj, nullptr, &exc);
    }
}

void DispatchClientEventLocally(int32_t eventId, void* msgStr) {
    auto* rt = Il2cpp();
    if (!rt) return;
    void* ceh = GetStaticSingleton("", "ClientEventHandler");
    if (!ceh) return;
    if (void* mHandle = rt->FindMethod(rt->GetObjectClass(ceh), "HandleEvent", 2)) {
        void* exc = nullptr;
        void* args[2] = { &eventId, msgStr ? msgStr : rt->NewString("") };
        rt->InvokeMethod(mHandle, ceh, args, &exc);
    }
}

std::string ReadSelfClientId() {
    auto* rt = Il2cpp();
    if (!rt) return {};
    void* kSgiAot = rt->FindClass("Recreate", "StaticGameInfoAot");
    if (!kSgiAot) return {};
    if (void* mGet = rt->FindMethod(kSgiAot, "get_selfClientId", 0)) {
        void* exc = nullptr;
        void* sObj = rt->InvokeMethod(mGet, nullptr, nullptr, &exc);
        if (sObj && !exc) return ReadStr(sObj);
    }
    void* sObj = nullptr;
    if (rt->GetStaticField(kSgiAot, "selfClientId", &sObj) && sObj) return ReadStr(sObj);
    return {};
}

void Hooked_JoinRoomAsHost(void* self, void* roomInfo, void* method) {
    if (g_origJoinRoomAsHost) g_origJoinRoomAsHost(self, roomInfo, method);
    auto* rt = Il2cpp();
    if (!rt || !self || !roomInfo || !IsHybridP2PEnabled()) return;

    void* exc = nullptr;
    void* kInfo = rt->GetObjectClass(roomInfo);
    if (void* mToHeo = kInfo ? rt->FindMethod(kInfo, "ToHeoProperty", 0) : nullptr) {
        void* heo = rt->InvokeMethod(mToHeo, roomInfo, nullptr, &exc);
        if (heo && !exc) {
            g_pendingHostProperty = heo;
            g_pendingHostPropertyHandle = rt->GcHandleNew(heo, false);
        }
    }

    void* ipObj = nullptr;
    rt->GetField(roomInfo, "p2pServerIp", &ipObj);
    std::string ipStr = ReadStr(ipObj);
    if (ipStr.empty()) ipStr = "127.0.0.1";

    void* mapObj = nullptr;
    void* modeObj = nullptr;
    rt->GetField(roomInfo, "mapIndexListStr", &mapObj);
    rt->GetField(roomInfo, "modeName", &modeObj);

    if (void* kSgi = rt->FindClass("", "StaticGameInfo")) {
        if (void* mCurInfo = rt->FindMethod(kSgi, "get_currentRoomInfo", 0)) {
            if (void* ri = rt->InvokeMethod(mCurInfo, nullptr, nullptr, &exc)) {
                if (mapObj) rt->CallMethodWithObject(ri, "SetMapIndexListStrForDisplay", mapObj);
            }
        }
        if (modeObj) {
            if (void* kHu = rt->FindClass("", "HelperUtil")) {
                if (void* mGetGm = rt->FindMethod(kHu, "GetGameModeBy", 1)) {
                    void* gmArgs[1] = { modeObj };
                    if (void* gm = rt->InvokeMethod(mGetGm, nullptr, gmArgs, &exc)) {
                        if (void* mSetGm = rt->FindMethod(kSgi, "set_accountSetGameMode", 1)) {
                            void* sgArgs[1] = { gm };
                            rt->InvokeMethod(mSetGm, nullptr, sgArgs, &exc);
                        }
                    }
                }
            }
        }
    }

    PaLog("[PA-P2P] JoinRoomAsHost: calling StartP2PServer('%s') prop=%p", ipStr.c_str(), g_pendingHostProperty);
    if (void* mStart = rt->FindMethod(rt->GetObjectClass(self), "StartP2PServer", 1)) {
        void* args[1] = { rt->NewString(ipStr.c_str()) };
        rt->InvokeMethod(mStart, self, args, &exc);
        PaLog("[PA-P2P] JoinRoomAsHost: StartP2PServer returned exc=%p", exc);
    }
    AttachPendingHostPropertyToServerAgent();
}

void* Hooked_ConnectByTraversal(void* hiddenRet, void* self, void* roomInfo, void* token, void* method) {
    auto* rt = Il2cpp();
    if (rt && self) {
        void* kLogic = rt->GetObjectClass(self);
        if (void* mRelay = kLogic ? rt->FindMethod(kLogic, "ConnectByRelay", 2) : nullptr) {
            if (void* pRelay = rt->GetMethodCodeFromMethod(mRelay)) {
                PaLog("[PA-P2P] ConnectByTraversal redirected straight to ConnectByRelay");
                return reinterpret_cast<fn_ConnectByTraversal_t>(pRelay)(hiddenRet, self, roomInfo, token, mRelay);
            }
        }
    }
    return g_origConnectByTraversal ? g_origConnectByTraversal(hiddenRet, self, roomInfo, token, method) : hiddenRet;
}

void Hooked_ServerManager_BoltStartDone(void* self, void* method) {
    if (g_origServerBoltStartDone) g_origServerBoltStartDone(self, method);
    auto* rt = Il2cpp();
    if (!rt || !self || !IsHybridP2PEnabled() || !IsHybridActive()) return;

    PaLog("[PA-P2P] ServerManager.BoltStartDone (hybrid=%d server=%d)", IsHybridActive() ? 1 : 0, IsServerActive() ? 1 : 0);
    void* exc = nullptr;
    if (void* mCreateUtil = rt->FindMethod(rt->GetObjectClass(self), "CreateNetworkUtilGo", 0)) {
        rt->InvokeMethod(mCreateUtil, self, nullptr, &exc);
    }
    AttachPendingHostPropertyToServerAgent();

    void* nim = GetStaticSingleton("Network", "NetworkInfoManager");
    if (!nim) nim = GetStaticSingleton("", "NetworkInfoManager");
    if (nim) {
        if (void* mLink = rt->FindMethod(rt->GetObjectClass(nim), "LinkHeoGameProperty", 0)) {
            rt->InvokeMethod(mLink, nim, nullptr, &exc);
            PaLog("[PA-P2P] NetworkInfoManager.LinkHeoGameProperty exc=%p", exc);
        }
    }

    EnsureGamerInfoManagerNetworkEntity();

    if (void* mAddLocal = rt->FindMethod(rt->GetObjectClass(self), "AddNewLocalGamerInfoForHybrid", 0)) {
        rt->InvokeMethod(mAddLocal, self, nullptr, &exc);
        PaLog("[PA-P2P] AddNewLocalGamerInfoForHybrid exc=%p", exc);
    }

    if (void* rl = GetStaticSingleton("HeoUi.RoomList", "RoomListUi")) {
        if (void* mHide = rt->FindMethod(rt->GetObjectClass(rl), "HideLoadingBox", 1)) {
            int32_t tr = 1;
            void* args[1] = { &tr };
            rt->InvokeMethod(mHide, rl, args, &exc);
        }
    }
    LoadSceneViaBolt(rt->NewString("RoomScene"), "BoltStartDone");
}

void* Hooked_ServerManager_CreateNewGamerInfo(void* self, void* accountIdStr, int32_t localId, int32_t indexInRoom, void* method) {
    if (g_origCreateNewGamerInfo) {
        if (void* existing = g_origCreateNewGamerInfo(self, accountIdStr, localId, indexInRoom, method)) {
            return existing;
        }
    }
    auto* rt = Il2cpp();
    if (!rt || !self) return nullptr;

    void* kSm = rt->GetObjectClass(self);
    void* mLocal = kSm ? rt->FindMethod(kSm, "CreateNewLocalGamerInfo", 2) : nullptr;
    if (!mLocal) return nullptr;

    void* exc = nullptr;
    void* args[2] = { accountIdStr, &localId };
    void* gi = rt->InvokeMethod(mLocal, nullptr, args, &exc);
    if (!gi || exc) {
        PaLog("[PA-P2P] CreateNewLocalGamerInfo failed exc=%p", exc);
        return nullptr;
    }

    std::string acc = ReadStr(accountIdStr);
    bool isAi = (acc == "AiClientId");
    if (void* kGi = rt->GetObjectClass(gi)) {
        if (void* mFirst = rt->FindMethod(kGi, "set_isFirstPlayer", 1)) {
            bool fp = !isAi && (localId == 0);
            void* fArgs[1] = { &fp };
            rt->InvokeMethod(mFirst, gi, fArgs, &exc);
        }
        if (isAi) {
            if (void* mCtrl = rt->FindMethod(kGi, "set_controlGained", 1)) {
                bool cg = false;
                void* cArgs[1] = { &cg };
                rt->InvokeMethod(mCtrl, gi, cArgs, &exc);
            }
        }
    }
    if (void* gim = GetStaticSingleton("", "GamerInfoManager")) {
        if (void* mAssign = rt->FindMethod(rt->GetObjectClass(gim), "AssignIndexInRoomToGamerInfo", 3)) {
            bool forbidObs = false;
            void* aArgs[3] = { gi, &indexInRoom, &forbidObs };
            rt->InvokeMethod(mAssign, gim, aArgs, &exc);
        }
        if (void* mGetLocalIdx = rt->FindMethod(rt->GetObjectClass(gim), "GetLocalIndex", 1)) {
            void* gArgs[1] = { gi };
            void* boxedIdx = rt->InvokeMethod(mGetLocalIdx, gim, gArgs, &exc);
            if (boxedIdx && !exc) {
                int32_t idxVal = *static_cast<int32_t*>(rt->UnboxObject(boxedIdx));
                if (void* mSetLocalIdx = rt->FindMethod(rt->GetObjectClass(gi), "set_localIndex", 1)) {
                    void* sArgs[1] = { &idxVal };
                    rt->InvokeMethod(mSetLocalIdx, gi, sArgs, &exc);
                }
            }
        }
    }
    PaLog("[PA-P2P] CreateNewGamerInfo('%s', localId=%d, indexInRoom=%d) -> %p", acc.c_str(), localId, indexInRoom, gi);
    return gi;
}

void Hooked_ServerManager_Connected(void* self, void* boltConnection, void* method) {
    if (g_origServerConnected) g_origServerConnected(self, boltConnection, method);
    auto* rt = Il2cpp();
    if (!rt || !self || !boltConnection || !IsHybridP2PEnabled()) return;

    void* token = nullptr;
    std::string playerId = GetConnectionPlayerId(boltConnection, &token);
    if (playerId.empty()) {
        PaLog("[PA-P2P] ServerManager.Connected: client AcceptToken has empty playerId");
        return;
    }

    void* boxedPaConn = BuildBoxedPaConnection(boltConnection);
    if (!boxedPaConn) return;

    void* dic = nullptr;
    void* exc = nullptr;
    if (rt->GetField(self, "clientIdToConnectionDic", &dic) && dic) {
        if (void* mSet = rt->FindMethod(rt->GetObjectClass(dic), "set_Item", 2)) {
            void* args[2] = { rt->NewString(playerId.c_str()), rt->UnboxObject(boxedPaConn) };
            rt->InvokeMethod(mSet, dic, args, &exc);
        }
    }

    RegisterClientGamersOnProperty(token, playerId);

    if (void* mAfter = rt->FindMethod(rt->GetObjectClass(self), "ConnectedAfterAddGamer", 1)) {
        void* args[1] = { rt->UnboxObject(boxedPaConn) };
        rt->InvokeMethod(mAfter, self, args, &exc);
        PaLog("[PA-P2P] ServerManager.PaConnected('%s') exc=%p", playerId.c_str(), exc);
    }
}

void Hooked_ServerManager_Disconnected(void* self, void* boltConnection, void* method) {
    if (g_origServerDisconnected) g_origServerDisconnected(self, boltConnection, method);
    auto* rt = Il2cpp();
    if (!rt || !self || !boltConnection || !IsHybridP2PEnabled()) return;

    std::string playerId = GetConnectionPlayerId(boltConnection);
    if (playerId.empty()) return;

    void* dic = nullptr;
    void* exc = nullptr;
    void* playerStr = rt->NewString(playerId.c_str());
    if (rt->GetField(self, "clientIdToConnectionDic", &dic) && dic) {
        if (void* mRem = rt->FindMethod(rt->GetObjectClass(dic), "Remove", 1)) {
            void* args[1] = { playerStr };
            rt->InvokeMethod(mRem, dic, args, &exc);
        }
    }
    if (void* mDestroy = rt->FindMethod(rt->GetObjectClass(self), "DestroyGamerForClient", 1)) {
        void* args[1] = { playerStr };
        rt->InvokeMethod(mDestroy, self, args, &exc);
    }
    if (void* boxedPaConn = BuildBoxedPaConnection(boltConnection)) {
        if (void* mNotify = rt->FindMethod(rt->GetObjectClass(self), "NotifyClientConnectionCallbacksDisconnected", 1)) {
            void* args[1] = { rt->UnboxObject(boxedPaConn) };
            rt->InvokeMethod(mNotify, self, args, &exc);
        }
    }
    PaLog("[PA-P2P] ServerManager.PaDisconnected('%s')", playerId.c_str());
}

void Hooked_ServerManager_SceneLoadLocalDone(void* self, void* mapStr, void* method) {
    if (g_origSceneLoadLocalDone) g_origSceneLoadLocalDone(self, mapStr, method);
    auto* rt = Il2cpp();
    if (!rt || !self || !IsHybridP2PEnabled()) return;

    std::string mapName = ReadStr(mapStr);
    rt->SetFieldReference(self, "m_CurrentSceneName", mapStr);
    bool t = true;
    rt->SetField(self, "isSceneLoaded", &t);

    void* exc = nullptr;
    if (void* mSetLoaded = rt->FindMethod(rt->GetObjectClass(self), "set_isSceneLoaded", 1)) {
        void* args[1] = { &t };
        rt->InvokeMethod(mSetLoaded, self, args, &exc);
    }

    void* cbUtil = nullptr;
    if (rt->GetField(self, "m_ServerSceneCallbackses", &cbUtil) && cbUtil) {
        void* args[1] = { mapStr };
        IterateCallbackUtility(cbUtil, "OnServerSceneLoadDone", 1, args);
    }
    PaLog("[PA-P2P] ServerManager.SceneLoadLocalDone('%s')", mapName.c_str());
}

void Hooked_ServerManager_SceneLoadRemoteDone(void* self, void* boltConnection, void* method) {
    if (g_origSceneLoadRemoteDone) g_origSceneLoadRemoteDone(self, boltConnection, method);
    auto* rt = Il2cpp();
    if (!rt || !self || !boltConnection || !IsHybridP2PEnabled()) return;

    // Scope registered network services + all GamerInfo entities to the newly synced remote client.
    void* servicesSet = nullptr;
    void* exc = nullptr;
    if (rt->GetField(self, "m_Services", &servicesSet) && servicesSet) {
        if (void* iter = rt->CallObjectGetter(servicesSet, "GetEnumerator")) {
            void* kIter = rt->GetObjectClass(iter);
            void* mMoveNext = kIter ? rt->FindMethod(kIter, "MoveNext", 0) : nullptr;
            void* mCurrent = kIter ? rt->FindMethod(kIter, "get_Current", 0) : nullptr;
            for (int guard = 0; mMoveNext && mCurrent && guard < 128; ++guard) {
                void* b = rt->InvokeMethod(mMoveNext, iter, nullptr, &exc);
                if (!b || exc || *static_cast<uint8_t*>(rt->UnboxObject(b)) == 0) break;
                if (void* ent = rt->InvokeMethod(mCurrent, iter, nullptr, &exc)) {
                    ScopeEntityToAllOrConnection(ent, boltConnection);
                }
            }
            if (void* mDisp = kIter ? rt->FindMethod(kIter, "Dispose", 0) : nullptr) {
                rt->InvokeMethod(mDisp, iter, nullptr, &exc);
            }
        }
    }
    if (void* gim = GetStaticSingleton("", "GamerInfoManager")) {
        if (void* list = rt->CallObjectGetter(gim, "get_allGamerInfo")) {
            int count = ReadIntGetter(list, "get_Count");
            void* mItem = rt->FindMethod(rt->GetObjectClass(list), "get_Item", 1);
            for (int32_t i = 0; mItem && i < count; ++i) {
                void* iArgs[1] = { &i };
                if (void* gi = rt->InvokeMethod(mItem, list, iArgs, &exc)) {
                    ScopeEntityToAllOrConnection(gi, boltConnection);
                }
            }
        }
    }

    std::string pid = GetConnectionPlayerId(boltConnection);
    if (!pid.empty()) {
        void* idSet = nullptr;
        if (rt->GetField(self, "newSceneLoadRemoteDoneAccountIdSet", &idSet) && idSet) {
            rt->CallMethodWithObject(idSet, "Add", rt->NewString(pid.c_str()));
        }
    }

    void* cbUtil = nullptr;
    if (rt->GetField(self, "m_ClientCallbackses", &cbUtil) && cbUtil) {
        void* args[1] = { boltConnection };
        IterateCallbackUtility(cbUtil, "OnClientSceneLoadDone", 1, args);
    }
    if (void* sni = GetStaticSingleton("Recreate.Scripts.Network", "StaticNetworkInfo")) {
        void* kInfo = rt->FindClass("Recreate.Scripts.Network", "StaticNetworkInfo/BasicConnectionInfo");
        if (void* mInvoke = rt->FindMethod(rt->GetObjectClass(sni), "InvokeSceneLoadRemoteDoneCallback", 1)) {
            if (kInfo) {
                void* boxed = rt->AllocObject(kInfo);
                if (boxed) {
                    int32_t boltMode = 0;
                    int32_t connType = 1;
                    rt->SetField(boxed, "networkMode", &boltMode);
                    rt->SetField(boxed, "connectionType", &connType);
                    rt->SetFieldReference(boxed, "boltConnection", boltConnection);
                    void* sArgs[1] = { rt->UnboxObject(boxed) };
                    rt->InvokeMethod(mInvoke, sni, sArgs, &exc);
                }
            }
        }
    }
    PaLog("[PA-P2P] ServerManager.SceneLoadRemoteDone('%s')", pid.c_str());
}

void Hooked_ServerManager_HandleEvent(void* self, int32_t eventId, void* eventTemplate, void* method) {
    if (g_origServerHandleEvent) g_origServerHandleEvent(self, eventId, eventTemplate, method);
    auto* rt = Il2cpp();
    if (!rt || !self || !eventTemplate || !IsHybridP2PEnabled()) return;

    void* kEvt = rt->GetObjectClass(eventTemplate);
    void* mGetStr = rt->FindMethod(kEvt, "GetStringParam", 1);
    void* mGetInt = rt->FindMethod(kEvt, "GetIntParam", 1);
    if (!mGetStr || !mGetInt) return;

    auto getStr = [&](int32_t idx) -> void* {
        void* exc = nullptr;
        void* args[1] = { &idx };
        return rt->InvokeMethod(mGetStr, eventTemplate, args, &exc);
    };
    auto getInt = [&](int32_t idx) -> int32_t {
        void* exc = nullptr;
        void* args[1] = { &idx };
        void* b = rt->InvokeMethod(mGetInt, eventTemplate, args, &exc);
        return (b && !exc) ? *static_cast<int32_t*>(rt->UnboxObject(b)) : 0;
    };

    void* kSm = rt->GetObjectClass(self);
    void* exc = nullptr;
    switch (eventId) {
    case kServerEventAddAi:
        if (void* m = rt->FindMethod(kSm, "AddAi", 1)) {
            int32_t p = getInt(1);
            void* a[1] = { &p };
            rt->InvokeMethod(m, self, a, &exc);
        }
        break;
    case kServerEventChangeRoomIndex:
        if (void* m = rt->FindMethod(kSm, "ChangeRoomIndex", 3)) {
            void* cid = getStr(0);
            int32_t gIdx = getInt(1);
            int32_t rIdx = getInt(2);
            void* a[3] = { cid, &gIdx, &rIdx };
            rt->InvokeMethod(m, nullptr, a, &exc);
        }
        break;
    case kServerEventCloseSeat:
    case kServerEventOpenSeat:
        if (void* m = rt->FindMethod(kSm, "SetRoomSeatState", 2)) {
            int32_t seat = getInt(1);
            bool closed = (eventId == kServerEventCloseSeat);
            void* a[2] = { &seat, &closed };
            rt->InvokeMethod(m, nullptr, a, &exc);
        }
        break;
    case kServerEventAddLocalCharacter:
        if (void* m = rt->FindMethod(kSm, "AddNewLocalPlayerHybrid", 1)) {
            int32_t joy = getInt(1);
            void* a[1] = { &joy };
            rt->InvokeMethod(m, self, a, &exc);
        }
        break;
    case kServerEventGameSceneLoadDone: {
        void* cid = getStr(0);
        for (const char* setName : { "newGameSceneLoadDoneAccountIdSet", "gameSceneLoadDoneAccountIdSet" }) {
            void* setObj = nullptr;
            if (rt->GetField(self, setName, &setObj) && setObj) {
                rt->CallMethodWithObject(setObj, "Add", cid);
            }
        }
        break;
    }
    case kServerEventRemoveGamer:
        if (void* gim = GetStaticSingleton("", "GamerInfoManager")) {
            if (void* mGetGi = rt->FindMethod(rt->GetObjectClass(gim), "GetGamerInfo", 1)) {
                int32_t gIdx = getInt(1);
                void* args[1] = { &gIdx };
                if (void* gi = rt->InvokeMethod(mGetGi, gim, args, &exc)) {
                    if (void* mDest = rt->FindMethod(kSm, "DestroyGamerImmediate", 1)) {
                        void* dArgs[1] = { gi };
                        rt->InvokeMethod(mDest, self, dArgs, &exc);
                    }
                }
            }
        }
        break;
    case kServerEventRemoveAllAccountGamer:
        if (void* m = rt->FindMethod(kSm, "DestroyAllGamerInfos", 1)) {
            void* cid = getStr(0);
            void* a[1] = { cid };
            rt->InvokeMethod(m, self, a, &exc);
        }
        break;
    default:
        break;
    }
}

void* Hooked_ServerAgent_AddGamer(void* hiddenRet, void* self, void* gamer, uint8_t checkSessionId, void* method) {
    if (!IsP2PRoomServerAgent(self) && g_origServerAgentAddGamer) {
        return g_origServerAgentAddGamer(hiddenRet, self, gamer, checkSessionId, method);
    }
    auto* rt = Il2cpp();
    if (!rt) return hiddenRet;

    void* exc = nullptr;
    if (gamer) {
        void* prop = rt->CallObjectGetter(self, "get_heoGameProperty");
        if (prop) {
            if (void* mAdd = rt->FindMethod(rt->GetObjectClass(prop), "AddGamer", 1)) {
                void* aArgs[1] = { gamer };
                rt->InvokeMethod(mAdd, prop, aArgs, &exc);
            }
        }
    }

    void* kRes = rt->FindClass("Recreate.Scripts.Network.OrchestratorAgent", "AddGamerResult");
    void* mBuildOk = kRes ? rt->FindMethod(kRes, "BuildSuccessResult", 0) : nullptr;
    void* okRes = mBuildOk ? rt->InvokeMethod(mBuildOk, nullptr, nullptr, &exc) : nullptr;

    void* retClass = rt->GetMethodReturnClass(method);
    uint32_t retSize = retClass ? rt->GetClassValueSize(retClass) : 0;
    void* boxedTask = retClass ? rt->AllocObject(retClass) : nullptr;
    if (boxedTask && retSize > 0) {
        if (void* mCtor = rt->FindMethod(retClass, ".ctor", 1)) {
            void* cArgs[1] = { okRes };
            rt->InvokeMethod(mCtor, rt->UnboxObject(boxedTask), cArgs, &exc);
        }
        memcpy(hiddenRet, rt->UnboxObject(boxedTask), retSize);
    }
    return hiddenRet;
}

void Hooked_ServerAgent_RemoveGamer(void* self, void* accountIdStr, void* sessionIdsList, uint8_t clearPs, void* method) {
    if (!IsP2PRoomServerAgent(self) && g_origServerAgentRemoveGamer) {
        g_origServerAgentRemoveGamer(self, accountIdStr, sessionIdsList, clearPs, method);
        return;
    }
    auto* rt = Il2cpp();
    if (!rt || !self || !accountIdStr || !sessionIdsList) return;
    void* prop = rt->CallObjectGetter(self, "get_heoGameProperty");
    if (!prop) return;
    void* mRem = rt->FindMethod(rt->GetObjectClass(prop), "RemoveGamer", 2);
    if (!mRem) return;

    int count = ReadIntGetter(sessionIdsList, "get_Count");
    void* mItem = rt->FindMethod(rt->GetObjectClass(sessionIdsList), "get_Item", 1);
    void* exc = nullptr;
    for (int32_t i = 0; mItem && i < count; ++i) {
        void* iArgs[1] = { &i };
        void* sess = rt->InvokeMethod(mItem, sessionIdsList, iArgs, &exc);
        if (sess && !exc) {
            void* rArgs[2] = { accountIdStr, sess };
            rt->InvokeMethod(mRem, prop, rArgs, &exc);
        }
    }
}

void Hooked_ServerAgent_EndServer(void* self, void* method) {
    if (!IsP2PRoomServerAgent(self) && g_origServerAgentEndServer) {
        g_origServerAgentEndServer(self, method);
        return;
    }
    auto* rt = Il2cpp();
    if (!rt || !self) return;
    void* exc = nullptr;
    if (void* mCb = rt->FindMethod(rt->GetObjectClass(self), "InvokeServerEndCallbacks", 0)) {
        rt->InvokeMethod(mCb, self, nullptr, &exc);
    }
    if (void* p2p = GetStaticSingleton("Recreate.Scripts.Network.P2PRoom", "P2PRoomLogic")) {
        if (void* mStop = rt->FindMethod(rt->GetObjectClass(p2p), "TryStopProxy", 0)) {
            rt->InvokeMethod(mStop, p2p, nullptr, &exc);
        }
    }
    if (void* kLauncher = rt->FindClass("Bolt", "BoltLauncher")) {
        if (void* mShut = rt->FindMethod(kLauncher, "Shutdown", 0)) {
            rt->InvokeMethod(mShut, nullptr, nullptr, &exc);
        }
    }
    PaLog("[PA-P2P] P2PRoomServerAgent.EndServer completed cleanly");
}

void* Hooked_ServerAgent_CreatePlayerSession(void* self, void* accountIdStr, void* method) {
    if (!IsP2PRoomServerAgent(self) && g_origServerAgentCreatePs) {
        return g_origServerAgentCreatePs(self, accountIdStr, method);
    }
    auto* rt = Il2cpp();
    if (!rt) return nullptr;
    return rt->NewString(("refix_ps_" + ReadStr(accountIdStr)).c_str());
}

uint8_t Hooked_ServerAgent_UpdateGameProperty(void* self, void* newProp, uint8_t isFirst, void* method) {
    if (!IsP2PRoomServerAgent(self) && g_origServerAgentUpdateProp) {
        return g_origServerAgentUpdateProp(self, newProp, isFirst, method);
    }
    auto* rt = Il2cpp();
    if (!rt || !self || !newProp) return 0;
    void* exc = nullptr;
    void* cur = rt->CallObjectGetter(self, "get_heoGameProperty");
    if (!cur) {
        rt->CallMethodWithObject(self, "set_heoGameProperty", newProp);
    } else if (cur != newProp) {
        if (void* mClone = rt->FindMethod(rt->GetObjectClass(cur), "CloneValueExceptGameSessionData", 1)) {
            void* args[1] = { newProp };
            rt->InvokeMethod(mClone, cur, args, &exc);
        }
    }
    return 1;
}

void Hooked_SendServerToSpecialClientEvent(int32_t eventId, void* clientIdStr, void* msgStr, void* method) {
    if (g_origSendServerToSpecial) g_origSendServerToSpecial(eventId, clientIdStr, msgStr, method);
    auto* rt = Il2cpp();
    if (!rt || !IsHybridP2PEnabled()) return;

    std::string targetCid = ReadStr(clientIdStr);
    std::string selfCid = ReadSelfClientId();
    if (!targetCid.empty() && targetCid == selfCid) {
        DispatchClientEventLocally(eventId, msgStr);
        return;
    }
    if (!IsBoltRunning()) return;

    void* kEv = rt->FindClass("", "ServerToSingleClientEvent");
    void* mCreate = kEv ? rt->FindMethod(kEv, "Create", 0) : nullptr;
    if (!mCreate) return;
    void* exc = nullptr;
    void* ev = rt->InvokeMethod(mCreate, nullptr, nullptr, &exc);
    if (!ev || exc) return;
    rt->CallMethodWithObject(ev, "set_clientId", clientIdStr);
    if (void* mSetId = rt->FindMethod(rt->GetObjectClass(ev), "set_eventId", 1)) {
        void* iArgs[1] = { &eventId };
        rt->InvokeMethod(mSetId, ev, iArgs, &exc);
    }
    rt->CallMethodWithObject(ev, "set_message", msgStr ? msgStr : rt->NewString(""));
    if (void* mSend = rt->FindMethod(rt->GetObjectClass(ev), "Send", 0)) {
        rt->InvokeMethod(mSend, ev, nullptr, &exc);
    }
}

void Hooked_SendServerToAllClientEvent(int32_t eventId, void* msgStr, void* method) {
    if (g_origSendServerToAll) g_origSendServerToAll(eventId, msgStr, method);
    auto* rt = Il2cpp();
    if (!rt || !IsHybridP2PEnabled()) return;

    if (IsHybridActive()) {
        DispatchClientEventLocally(eventId, msgStr);
    }
    if (!IsBoltRunning()) return;

    void* kEv = rt->FindClass("", "ServerToAllClientEvent");
    void* mCreate = kEv ? rt->FindMethod(kEv, "Create", 0) : nullptr;
    if (!mCreate) return;
    void* exc = nullptr;
    void* ev = rt->InvokeMethod(mCreate, nullptr, nullptr, &exc);
    if (!ev || exc) return;
    if (void* mSetId = rt->FindMethod(rt->GetObjectClass(ev), "set_eventId", 1)) {
        void* iArgs[1] = { &eventId };
        rt->InvokeMethod(mSetId, ev, iArgs, &exc);
    }
    rt->CallMethodWithObject(ev, "set_message", msgStr ? msgStr : rt->NewString(""));
    if (void* mSend = rt->FindMethod(rt->GetObjectClass(ev), "Send", 0)) {
        rt->InvokeMethod(mSend, ev, nullptr, &exc);
    }
}

void Hooked_SceneHelper_BoltLoadScene(void* sceneNameStr, void* method) {
    if (g_origBoltLoadScene) g_origBoltLoadScene(sceneNameStr, method);
    if (!IsHybridP2PEnabled() || !IsBoltRunningAndServer()) return;
    LoadSceneViaBolt(sceneNameStr, "SceneHelper.BoltLoadScene");
}

void Hooked_BaseLoopController_ChangeScene(void* self, void* method) {
    if (g_origBaseLoopChangeScene) g_origBaseLoopChangeScene(self, method);
    HandleMapsLoopChangeScene(self);
}

void Hooked_RecreateLogger_LogError(void* message, void* method) {
    if (g_origLogError) g_origLogError(message, method);
    auto* rt = Il2cpp();
    if (!rt || !message) return;
    char textBuf[1024] = {};
    if (!rt->ObjectToDisplayString(message, textBuf, sizeof(textBuf))) return;
    std::string text(textBuf);
    static constexpr const char* kPrefixes[] = {
        "[Kart", "[Server", "[P2P", "[Client", "[MapsLoop", "[Bolt", "[ConnectRoom", "[NetworkInfo", "[QuickMatch"
    };
    for (const char* p : kPrefixes) {
        if (text.find(p) != std::string::npos) {
            PaLog("[PA-CSharpErr] %s", text.c_str());
            break;
        }
    }
}

} // namespace

bool IsHybridP2PEnabled() {
    static bool s_checked = false;
    static bool s_enabled = true;
    if (!s_checked) {
        s_checked = true;
        s_enabled = ReadIniBoolLocal("P2P", "UseHybridP2P", true);
    }
    return s_enabled;
}

bool HandleMapsLoopStartGame(void* mapsLoopController) {
    auto* rt = Il2cpp();
    if (!rt || !mapsLoopController || !IsHybridP2PEnabled() || !IsBoltRunningAndServer()) return false;

    void* mEnter = nullptr;
    for (void* k = rt->GetObjectClass(mapsLoopController); k && !mEnter; k = rt->GetParentClass(k)) {
        mEnter = rt->FindMethod(k, "EnterNextMapAsync", 3);
    }
    if (!mEnter) return false;
    bool disableCam = true;
    void* args[3] = { nullptr, nullptr, &disableCam };
    void* exc = nullptr;
    rt->InvokeMethod(mEnter, mapsLoopController, args, &exc);
    PaLog("[PA-P2P] MapsLoopController.StartGame -> EnterNextMapAsync exc=%p", exc);
    return true;
}

bool HandleMapsLoopChangeScene(void* mapsLoopController) {
    auto* rt = Il2cpp();
    if (!rt || !mapsLoopController || !IsHybridP2PEnabled() || !IsBoltRunningAndServer()) return false;

    void* nextSceneStr = rt->CallObjectGetter(mapsLoopController, "GetNextSceneName");
    std::string nextName = ReadStr(nextSceneStr);
    if (nextName.empty()) {
        nextName = "RoomScene";
        nextSceneStr = rt->NewString("RoomScene");
    }

    bool isGameScene = false;
    void* exc = nullptr;
    if (void* kSh = rt->FindClass("", "SceneHelper")) {
        if (void* mIsGame = rt->FindMethod(kSh, "IsGameScene", 1)) {
            void* a[1] = { nextSceneStr };
            void* boxed = rt->InvokeMethod(mIsGame, nullptr, a, &exc);
            if (boxed && !exc) isGameScene = *static_cast<uint8_t*>(rt->UnboxObject(boxed)) != 0;
        }
    }

    void* preChange = nullptr;
    for (void* k = rt->GetObjectClass(mapsLoopController); k; k = rt->GetParentClass(k)) {
        if (rt->GetField(mapsLoopController, "preChangeScene", &preChange) && preChange) break;
    }
    if (preChange) {
        if (void* mInvoke = rt->FindMethod(rt->GetObjectClass(preChange), "Invoke", 1)) {
            void* args[1] = { &isGameScene };
            rt->InvokeMethod(mInvoke, preChange, args, &exc);
        }
    }

    if (isGameScene) {
        int32_t nextIdx = ReadIntGetter(mapsLoopController, "get_nextSceneIndex");
        void* msgStr = rt->NewString(nextIdx > 0 ? std::to_string(nextIdx).c_str() : "0");
        Hooked_SendServerToAllClientEvent(kClientEventRoomSceneLoadBegin, msgStr, nullptr);
    }

    LoadSceneViaBolt(nextSceneStr, "MapsLoop.ChangeScene");
    return true;
}

void InstallHooks() {
    auto* rt = Il2cpp();
    if (!rt) return;

    auto queue = [&](const char* ns, const char* cls, const char* method, int argc, void* detour, void** orig) {
        void* k = rt->FindClass(ns, cls);
        if (!k) {
            PaLog("[PA-P2P] Class not found: %s.%s", ns[0] ? ns : "<global>", cls);
            return;
        }
        void* m = rt->FindMethod(k, method, argc);
        if (!m && strcmp(method, "HandleEvent") == 0) {
            m = rt->FindMethodBySuffix(k, method, argc);
        }
        void* code = m ? rt->GetMethodCodeFromMethod(m) : nullptr;
        if (code && rt->QueueHook(code, detour, orig)) {
            PaLog("[PA-P2P] Hooked %s.%s.%s(%d) at %p", ns[0] ? ns : "<global>", cls, method, argc, code);
        } else {
            PaLog("[PA-P2P] Hook skipped: %s.%s.%s(%d) m=%p code=%p", ns[0] ? ns : "<global>", cls, method, argc, m, code);
        }
    };

    auto hookSlot = [&](const char* ns, const char* cls, const char* method, int argc, void* detour, void** orig) {
        void* k = rt->FindClass(ns, cls);
        if (!k) {
            PaLog("[PA-P2P] Class not found: %s.%s", ns[0] ? ns : "<global>", cls);
            return;
        }
        void* m = rt->FindMethod(k, method, argc);
        if (!m && strcmp(method, "HandleEvent") == 0) {
            m = rt->FindMethodBySuffix(k, method, argc);
        }
        if (m && rt->HookMethodSlot(k, m, detour, orig)) {
            PaLog("[PA-P2P] Hooked slot %s.%s.%s(%d) m=%p", ns[0] ? ns : "<global>", cls, method, argc, m);
        } else {
            PaLog("[PA-P2P] Slot hook skipped: %s.%s.%s(%d) m=%p", ns[0] ? ns : "<global>", cls, method, argc, m);
        }
    };

    queue("Recreate.Scripts.Network.P2PRoom", "P2PRoomLogic", "JoinRoomAsHost", 1,
          (void*)&Hooked_JoinRoomAsHost, (void**)&g_origJoinRoomAsHost);
    queue("Recreate.Scripts.Network.P2PRoom", "P2PRoomLogic", "ConnectByTraversal", 2,
          (void*)&Hooked_ConnectByTraversal, (void**)&g_origConnectByTraversal);

    hookSlot("Network", "ServerManager", "BoltStartDone", 0,
             (void*)&Hooked_ServerManager_BoltStartDone, (void**)&g_origServerBoltStartDone);
    queue("Network", "ServerManager", "Connected", 1,
          (void*)&Hooked_ServerManager_Connected, (void**)&g_origServerConnected);
    queue("Network", "ServerManager", "Disconnected", 1,
          (void*)&Hooked_ServerManager_Disconnected, (void**)&g_origServerDisconnected);
    hookSlot("Network", "ServerManager", "SceneLoadLocalDone", 1,
             (void*)&Hooked_ServerManager_SceneLoadLocalDone, (void**)&g_origSceneLoadLocalDone);
    hookSlot("Network", "ServerManager", "SceneLoadRemoteDone", 1,
             (void*)&Hooked_ServerManager_SceneLoadRemoteDone, (void**)&g_origSceneLoadRemoteDone);
    hookSlot("Network", "ServerManager", "HandleEvent", 2,
             (void*)&Hooked_ServerManager_HandleEvent, (void**)&g_origServerHandleEvent);

    queue("Recreate.Scripts.Network.OrchestratorAgent", "ServerAgent", "AddGamer", 2,
          (void*)&Hooked_ServerAgent_AddGamer, (void**)&g_origServerAgentAddGamer);
    queue("Recreate.Scripts.Network.OrchestratorAgent", "ServerAgent", "RemoveGamer", 3,
          (void*)&Hooked_ServerAgent_RemoveGamer, (void**)&g_origServerAgentRemoveGamer);
    queue("Recreate.Scripts.Network.OrchestratorAgent", "ServerAgent", "EndServer", 0,
          (void*)&Hooked_ServerAgent_EndServer, (void**)&g_origServerAgentEndServer);
    queue("Recreate.Scripts.Network.OrchestratorAgent", "ServerAgent", "CreatePlayerSession", 1,
          (void*)&Hooked_ServerAgent_CreatePlayerSession, (void**)&g_origServerAgentCreatePs);
    queue("Recreate.Scripts.Network.OrchestratorAgent", "ServerAgent", "UpdateGameProperty", 2,
          (void*)&Hooked_ServerAgent_UpdateGameProperty, (void**)&g_origServerAgentUpdateProp);

    queue("", "SceneHelper", "BoltLoadScene", 1,
          (void*)&Hooked_SceneHelper_BoltLoadScene, (void**)&g_origBoltLoadScene);

    queue("Recreate", "RecreateLogger", "LogError", 1,
          (void*)&Hooked_RecreateLogger_LogError, (void**)&g_origLogError);
}

} // namespace pa::p2p
