using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Linq;
using System.Reflection;
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using System.Runtime.Loader;
using System.Threading;
using Mono.Cecil;
using Mono.Cecil.Cil;

namespace ReFixFusionShared;

// Host hooks called from the generated Fusion 2.1.x+ adapters and patched Fusion.Runtime methods.
// Must remain public so the dynamically emitted assembly can bind directly to these static helpers.
public static unsafe class FusionRuntimeHooks {
    internal static Action<int> PlayerJoinedHandler;
    internal static Action<int> PlayerLeftHandler;
    internal static Action ServerStartHandler;
    internal static Action<object, uint, int, int> ObjectChangedHandler;
    internal static Action<object, int, int, byte[]> InternalMessageHandler;
    internal static Func<bool> SocketPollHandler;
    internal static Func<nint, nint, int, int> SocketReceiveHandler; // (out actor ptr, buf, len) -> bytes
    internal static Func<int, nint, int, bool, int> SocketSendHandler; // (actor, buf, len, reliable) -> bytes
    // Transport ack lag in packets, read by patched Fusion.Sockets.
    // High while a player is joining / loading a scene so object
    // headers are resent until captured; low afterwards so client
    // RTT/timeout logic sees prompt acks.
    public static int AckLagPackets = 96;
    public static long AckMaskValue = -1;

    public static void NotifyPlayerJoined(int playerRaw) => PlayerJoinedHandler?.Invoke(playerRaw);
    public static void NotifyPlayerLeft(int playerRaw) => PlayerLeftHandler?.Invoke(playerRaw);
    public static void NotifyServerStart() => ServerStartHandler?.Invoke();
    public static void NotifyObjectChanged(object sim, uint idRaw, int playerRaw, int changeType) =>
        ObjectChangedHandler?.Invoke(sim, idRaw, playerRaw, changeType);
    public static void OnMessageInternalCompat(object sim, int sourcePlayerRaw, int internalType, byte[] payload) =>
        InternalMessageHandler?.Invoke(sim, sourcePlayerRaw, internalType, payload);

    static int _skipEchoLogCount;
    static int _applyLogCount;
    public static void LogApply(object rep, object meta, bool isCreate) {
        try {
            try {
                object wl = rep.GetType().GetField("_words", BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Instance)?.GetValue(rep);
                if (wl != null) {
                    int count = Convert.ToInt32(wl.GetType().GetField("_count", BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Instance)?.GetValue(wl));
                    var arr = wl.GetType().GetField("_words", BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Instance)?.GetValue(wl) as Array;
                    // ApplyData only writes received words into a snapshot;
                    // in the plugin role the meta itself must carry the
                    // authoritative data, otherwise WriteObject forwards
                    // zeroed words to other players (guest gets an empty
                    // SceneInfo/avatar/store). Copy data words into the
                    // meta and mark them changed for forwarding.
                    try {
                        object rawPtrObj = meta.GetType().GetMethod("get_RawPtr")?.Invoke(meta, null);
                        object changesObj = meta.GetType().GetMethod("get_ChangesRaw")?.Invoke(meta, null);
                        object simObj = rep.GetType().GetField("_simulation", BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Instance)?.GetValue(rep);
                        int tickRaw = 2;
                        if (simObj != null) {
                            object tick = simObj.GetType().GetProperty("Tick")?.GetValue(simObj);
                            if (tick != null) tickRaw = Convert.ToInt32(tick.GetType().GetField("Raw")?.GetValue(tick)) * 2 + 2;
                        }
                        if (rawPtrObj != null && arr != null) {
                            IntPtr rp; unsafe { rp = new IntPtr(System.Reflection.Pointer.Unbox(rawPtrObj)); }
                            IntPtr cp = IntPtr.Zero;
                            if (changesObj != null) unsafe { cp = new IntPtr(System.Reflection.Pointer.Unbox(changesObj)); }
                            int wordCount = Convert.ToInt32(meta.GetType().GetField("WordCount", BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Instance)?.GetValue(meta));
                            for (int i = 0; i < count && i < arr.Length; i++) {
                                object item = arr.GetValue(i);
                                int idx = Convert.ToInt32(item.GetType().GetField("Item1")?.GetValue(item));
                                int val = Convert.ToInt32(item.GetType().GetField("Item2")?.GetValue(item));
                                if (idx >= 1 && idx < wordCount && idx != 9 && idx != 10) {
                                    Marshal.WriteInt32(rp, idx * 4, val);
                                    if (cp != IntPtr.Zero) Marshal.WriteInt32(cp, idx * 4, tickRaw);
                                    if (idx == 1 && (val & 0xffff) >= 20) {
                                        // Real header arrived for a relay meta
                                        // created data-only: adopt its word and
                                        // behaviour counts so forwarding carries
                                        // a header the guest can allocate from.
                                        try {
                                            var wcF = meta.GetType().GetField("WordCount", BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Instance);
                                            wcF?.SetValue(meta, Convert.ChangeType(val & 0xffff, wcF.FieldType));
                                            var bcF = meta.GetType().GetField("BehaviourCount", BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Instance);
                                            bcF?.SetValue(meta, Convert.ChangeType((val >> 16) & 0xffff, bcF.FieldType));
                                        } catch { }
                                    }
                                }
                            }
                        }
                    } catch (Exception ex) { Console.WriteLine($"[server] apply-to-meta failed: {ex.Message}"); }
                }
            } catch { }
        } catch (Exception ex) { Console.WriteLine($"[server] apply failed: {ex.Message}"); }
    }
    public static void LogCreateException(object ex) { }
    static int _headerLogCount;
    public static void LogHeader(uint idRaw, int wordCount, int saRaw, int flags) { }
    static int _tryCreateLogCount;
    public static void LogTryCreate(uint idRaw) { }
    // Called from patched StateReplicator.WriteStructs/WriteUsingAllObjects
    // in the server/plugin role: true when this object must not be echoed
    // back to the receiving player because that player is its state
    // authority (exact SA, or the master client for MasterClient-owned
    // internal structs like SceneInfo/Physics). Internal structs owned by
    // nobody / a placeholder player (RuntimeConfig, per-player data) are
    // still sent, clients need them to finish joining.
    public static bool ShouldSkipEcho(object sim, object meta, object playerRef) {
        try {
            var metaType = meta.GetType();
            object sa = metaType.GetProperty("StateAuthority")?.GetValue(meta);
            int saRaw = Convert.ToInt32(sa.GetType().GetField("Raw").GetValue(sa));
            int playerRaw = Convert.ToInt32(playerRef.GetType().GetField("Raw").GetValue(playerRef));
            bool skip = saRaw == playerRaw;
            if (metaType.GetProperty("IsStruct")?.GetValue(meta) is bool isStruct && isStruct) {
                object idObj = metaType.GetProperty("Id")?.GetValue(meta);
                int idRaw = Convert.ToInt32(idObj.GetType().GetField("Raw").GetValue(idObj));
                // Internal reserved structs (SceneInfo/Physics/RuntimeConfig,
                // id < 1024) must always be sent, even when the placeholder
                // state authority EnsureInternalAuthority stamps on
                // RuntimeConfig (PlayerRef.FromIndex(3)) happens to equal
                // the receiving player. That collision is exactly a guest
                // rejoining as actor 3: skipping RuntimeConfig left it in
                // "Conectando..." forever because it never received the
                // config it needs to start ticking.
                if (idRaw < 1024) return false;
                if (!skip) {
                // Per-player data structs (id >= 1024, SA None): echoing a
                // player's own data back triggers avatar spawn before scene
                // attach completes; the spawner retries a few times and gives
                // up, leaving an empty store. Other players still receive it.
                if (idRaw >= 1024) {
                    object rawPtr = metaType.GetMethod("get_RawPtr")?.Invoke(meta, null);
                    if (rawPtr != null) {
                        IntPtr ptr;
                        unsafe { ptr = new IntPtr(System.Reflection.Pointer.Unbox(rawPtr)); }
                        int ownerRaw = Marshal.ReadInt32(ptr, 34 * 4);
                        if (ownerRaw == playerRaw) skip = true;
                    }
                }
                }
            }
            if (false && !skip && saRaw == -1) { // MasterClient identifier (disabled: host needs SceneInfo echo)
                var playerRefType = sa.GetType();
                object player = playerRefType.GetMethod("FromRaw", BindingFlags.Public | BindingFlags.Static)
                    .Invoke(null, new object[] { playerRaw });
                var isStateAuth = sim.GetType().GetMethods(BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Instance)
                    .First(m => m.Name == "IsStateAuthority" && m.GetParameters().Length == 2 &&
                                m.GetParameters()[0].ParameterType.Name == "NetworkObjectMeta");
                skip = (bool)isStateAuth.Invoke(sim, new[] { meta, player });
            }
            return skip;
        } catch (Exception ex) {
            Console.WriteLine($"[server] ShouldSkipEcho failed: {ex.InnerException?.Message ?? ex.Message}");
            return false;
        }
    }

    public static bool SocketPoll() => SocketPollHandler != null && SocketPollHandler();
    public static int SocketReceive(out int actor, void* buffer, int bufferLength) {
        actor = 0;
        if (SocketReceiveHandler == null) return 0;
        fixed (int* pActor = &actor) {
            return SocketReceiveHandler((nint)pActor, (nint)buffer, bufferLength);
        }
    }
    public static int SocketSend(int actor, void* buffer, int bufferLength, bool reliable) =>
        SocketSendHandler != null ? SocketSendHandler(actor, (nint)buffer, bufferLength, reliable) : 0;
}

sealed class FusionDynamicContext : AssemblyLoadContext {
    readonly string _managedDir;
    readonly Dictionary<string, Assembly> _loaded = new Dictionary<string, Assembly>(StringComparer.OrdinalIgnoreCase);

    public FusionDynamicContext(string managedDir) : base("ReFixFusionDynamic", isCollectible: false) {
        _managedDir = managedDir;
    }

    protected override Assembly Load(AssemblyName assemblyName) {
        string name = assemblyName.Name ?? "";
        if (name == "ReFixFusionShared") return typeof(Program).Assembly;
        if (_loaded.TryGetValue(name, out Assembly cached)) return cached;

        if (name == "UnityEngine.CoreModule") {
            return null; // Resolved once via UnityRuntime.Install on Default ALC so UnityJson and Fusion share one assembly
        }

        if (name == "Fusion.Runtime") {
            string rtPath = FindManagedFile("Fusion.Runtime.dll");
            byte[] patched = DynamicFusionPatcher.PatchRuntime(rtPath, _managedDir);
            var asm = LoadFromStream(new MemoryStream(patched));
            _loaded[name] = asm;
            return asm;
        }

        if (!name.StartsWith("Fusion.", StringComparison.OrdinalIgnoreCase) &&
            !name.StartsWith("Photon", StringComparison.OrdinalIgnoreCase) &&
            !name.StartsWith("UnityEngine", StringComparison.OrdinalIgnoreCase) &&
            !name.Equals("NanoSockets", StringComparison.OrdinalIgnoreCase)) {
            return null;
        }

        if (name == "Fusion.Sockets") {
            string skPath = FindManagedFile("Fusion.Sockets.dll");
            byte[] patched = DynamicFusionPatcher.PatchSockets(skPath, _managedDir);
            var asm = LoadFromStream(new MemoryStream(patched));
            _loaded[name] = asm;
            return asm;
        }

        string candidate = FindManagedFile(name + ".dll");
        if (candidate != null) {
            var asm = LoadFromAssemblyPath(candidate);
            _loaded[name] = asm;
            return asm;
        }
        return null;
    }

    protected override IntPtr LoadUnmanagedDll(string unmanagedDllName) {
        string file = unmanagedDllName.EndsWith(".dll", StringComparison.OrdinalIgnoreCase)
            ? unmanagedDllName
            : unmanagedDllName + ".dll";
        string[] candidates = {
            Path.GetFullPath(Path.Combine(_managedDir, "..", "Plugins", "x86_64", file)),
            Path.GetFullPath(Path.Combine(_managedDir, "..", "Plugins", file)),
            Path.Combine(AppContext.BaseDirectory, file),
            Path.Combine(_managedDir, file),
        };
        foreach (string c in candidates) {
            if (File.Exists(c)) return LoadUnmanagedDllFromPath(c);
        }
        return IntPtr.Zero;
    }

    string FindManagedFile(string fileName) {
        string p1 = Path.Combine(_managedDir, fileName);
        if (File.Exists(p1)) return p1;
        string p2 = Path.Combine(AppContext.BaseDirectory, fileName);
        if (File.Exists(p2)) return p2;
        return null;
    }
}

static class DynamicFusionPatcher {
    static void PublicizeAll(ModuleDefinition mod) {
        void WalkType(TypeDefinition t) {
            if (t.Name == "<Module>") {
                foreach (var nt in t.NestedTypes) WalkType(nt);
                return;
            }
            var vis = t.IsNested ? Mono.Cecil.TypeAttributes.NestedPublic : Mono.Cecil.TypeAttributes.Public;
            t.Attributes = (t.Attributes & ~Mono.Cecil.TypeAttributes.VisibilityMask) | vis;
            foreach (var f in t.Fields) {
                f.Attributes = (f.Attributes & ~Mono.Cecil.FieldAttributes.FieldAccessMask) | Mono.Cecil.FieldAttributes.Public;
            }
            foreach (var m in t.Methods) {
                if (!m.HasOverrides) {
                    m.Attributes = (m.Attributes & ~Mono.Cecil.MethodAttributes.MemberAccessMask) | Mono.Cecil.MethodAttributes.Public;
                }
            }
            foreach (var nt in t.NestedTypes) WalkType(nt);
        }
        foreach (var t in mod.Types) WalkType(t);
    }

    public static byte[] PatchSockets(string socketsPath, string managedDir) {
        using var resolver = new DefaultAssemblyResolver();
        resolver.AddSearchDirectory(managedDir);
        resolver.AddSearchDirectory(AppContext.BaseDirectory);
        using var skAsm = AssemblyDefinition.ReadAssembly(socketsPath, new ReaderParameters { AssemblyResolver = resolver });
        PublicizeAll(skAsm.MainModule);
        // Lag transport acks from the plugin role: clients delta-compress
        // object state against the last acked tick, and scene-object
        // headers are only marked changed once at spawn. If the first
        // packet carrying a header is dropped before the headless
        // simulation accepts the connection, a prompt ack advances the
        // client's base tick past the header change and it is never
        // resent, so a joining guest receives data-only updates for
        // objects it cannot create (empty store, no HUD). Acking a
        // fixed window behind keeps the base tick old enough for the
        // header to be resent until this server has captured it, while
        // still draining the client's send window.
        TypeDefinition connType = skAsm.MainModule.GetType("Fusion.Sockets.V2.Connection");
        MethodDefinition sendPacket = connType?.Methods.FirstOrDefault(m => m.Name == "SendPacket");
        if (sendPacket != null && sendPacket.HasBody) {
            var il = sendPacket.Body.GetILProcessor();
            var instrs = sendPacket.Body.Instructions;
            for (int i = 0; i + 1 < instrs.Count; i++) {
                if (instrs[i].OpCode == OpCodes.Ldfld &&
                    instrs[i].Operand is FieldReference frSeq && frSeq.Name == "RecvSequence" &&
                    instrs[i + 1].OpCode == OpCodes.Stfld &&
                    instrs[i + 1].Operand is FieldReference frAck && frAck.Name == "AckSequence") {
                    var ackLagField = skAsm.MainModule.ImportReference(
                        typeof(FusionRuntimeHooks).GetField(nameof(FusionRuntimeHooks.AckLagPackets)));
                    il.InsertAfter(instrs[i], il.Create(OpCodes.Conv_U2));
                    il.InsertAfter(instrs[i], il.Create(OpCodes.Sub));
                    il.InsertAfter(instrs[i], il.Create(OpCodes.Ldsfld, ackLagField));
                    Console.WriteLine("[plugin] Patched V2.Connection.SendPacket ack lag (sequence)");
                }
                if (instrs[i].OpCode == OpCodes.Ldfld &&
                    instrs[i].Operand is FieldReference frMask && frMask.Name == "RecvMask" &&
                    instrs[i + 1].OpCode == OpCodes.Stfld &&
                    instrs[i + 1].Operand is FieldReference frAckMask && frAckMask.Name == "AckMask") {
                    // Stack here is header ptr + connection; drop the
                    // connection and ack every sequence in the window.
                    instrs[i].OpCode = OpCodes.Pop;
                    instrs[i].Operand = null;
                    var ackMaskField = skAsm.MainModule.ImportReference(
                        typeof(FusionRuntimeHooks).GetField(nameof(FusionRuntimeHooks.AckMaskValue)));
                    il.InsertAfter(instrs[i], il.Create(OpCodes.Ldsfld, ackMaskField));
                    Console.WriteLine("[plugin] Patched V2.Connection.SendPacket ack lag (mask)");
                }
            }
        }
        using var ms = new MemoryStream();
        skAsm.Write(ms);
        return ms.ToArray();
    }

    public static byte[] PatchRuntime(string runtimePath, string managedDir) {
        using var resolver = new DefaultAssemblyResolver();
        resolver.AddSearchDirectory(managedDir);
        resolver.AddSearchDirectory(AppContext.BaseDirectory);
        using var rtAsm = AssemblyDefinition.ReadAssembly(runtimePath, new ReaderParameters { AssemblyResolver = resolver });
        var module = rtAsm.MainModule;
        PublicizeAll(module);

        // Guard StateReplicator.ReadObjectUpdate_TryCreateNew when RecvContext.Connection is null on the headless host.
        TypeDefinition simType = module.GetType("Fusion.Simulation");
        TypeDefinition repType = simType?.NestedTypes.FirstOrDefault(t => t.Name == "StateReplicator");
        MethodDefinition tryCreate = repType?.Methods.FirstOrDefault(m => m.Name == "ReadObjectUpdate_TryCreateNew");
        if (tryCreate != null && tryCreate.HasBody) {
            var il = tryCreate.Body.GetILProcessor();
            var instrs = tryCreate.Body.Instructions;
            for (int i = 0; i < instrs.Count; i++) {
                if (instrs[i].OpCode == OpCodes.Ldfld &&
                    instrs[i].Operand is FieldReference fr &&
                    fr.Name == "Connection" &&
                    fr.DeclaringType.Name == "RecvContext" &&
                    i + 1 < instrs.Count &&
                    instrs[i + 1].Operand is FieldReference frId) {
                    // Walk backwards to locate the topology bne.un branch target
                    Instruction skipTarget = null;
                    for (int j = i - 1; j >= Math.Max(0, i - 10); j--) {
                        if ((instrs[j].OpCode == OpCodes.Bne_Un || instrs[j].OpCode == OpCodes.Bne_Un_S) &&
                            instrs[j].Operand is Instruction target) {
                            skipTarget = target;
                            break;
                        }
                    }
                    if (skipTarget != null) {
                        Instruction afterConn = instrs[i].Next;
                        il.InsertAfter(instrs[i], il.Create(OpCodes.Br, skipTarget));
                        il.InsertAfter(instrs[i], il.Create(OpCodes.Pop));
                        il.InsertAfter(instrs[i], il.Create(OpCodes.Brtrue_S, afterConn));
                        il.InsertAfter(instrs[i], il.Create(OpCodes.Dup));
                        Console.WriteLine("[plugin] Patched StateReplicator.ReadObjectUpdate_TryCreateNew for headless Connection");
                        break;
                    }
                }
            }
        }

        // WriteObject_WriteData writes header PluginVersion before the word
        // deltas when topology is Shared, but the client GetWords parser
        // treats that value as the first delta (0 terminates the object).
        // The game's config topology is 0, so suppress the plugin version.
        MethodDefinition writeData = repType?.Methods.FirstOrDefault(m => m.Name == "WriteObject_WriteData");
        if (writeData != null && writeData.HasBody) {
            var instrs = writeData.Body.Instructions;
            for (int i = 0; i + 2 < instrs.Count; i++) {
                if (instrs[i].OpCode == OpCodes.Callvirt &&
                    instrs[i].Operand is MethodReference mr && mr.Name == "get_Topology" &&
                    instrs[i + 1].OpCode == OpCodes.Ldc_I4_2 &&
                    (instrs[i + 2].OpCode == OpCodes.Bne_Un || instrs[i + 2].OpCode == OpCodes.Bne_Un_S)) {
                    instrs[i + 1].OpCode = OpCodes.Ldc_I4;
                    instrs[i + 1].Operand = 999;
                    Console.WriteLine("[plugin] Patched StateReplicator.WriteObject_WriteData to skip PluginVersion");
                    break;
                }
            }
        }

        // The mirror image on receive: Shared clients write PluginVersion
        // after the object id, but ReadObjectUpdate_GetWords parses the next
        // value as a word delta, and PluginVersion 0 terminates the object.
        // The headless server therefore discarded every client object update
        // and never created scene metas, so a joining guest got an empty,
        // isolated scene. The cloud plugin strips PluginVersion on receive
        // and omits it when forwarding (patch above); strip it here too,
        // only in the server/plugin role (Shared topology, Server mode).
        MethodDefinition getWords = repType?.Methods.FirstOrDefault(m => m.Name == "ReadObjectUpdate_GetWords");
        if (getWords != null && getWords.HasBody) {
            var instrs = getWords.Body.Instructions;
            FieldDefinition simField = repType.Fields.FirstOrDefault(f => f.Name == "_simulation");
            MethodDefinition getTopology = simType?.Methods.FirstOrDefault(m => m.Name == "get_Topology");
            MethodDefinition getMode = simType?.Methods.FirstOrDefault(m => m.Name == "get_Mode");
            FieldReference readField = null;
            MethodReference uintVar = null;
            foreach (var ins in instrs) {
                if (readField == null && ins.OpCode == OpCodes.Ldfld &&
                    ins.Operand is FieldReference fr && fr.Name == "Read" &&
                    fr.DeclaringType.Name == "RecvContext") readField = fr;
                if (uintVar == null && ins.OpCode == OpCodes.Callvirt &&
                    ins.Operand is MethodReference mr && mr.Name == "UIntVar") uintVar = mr;
            }
            for (int i = 0; i + 1 < instrs.Count; i++) {
                // _words.Clear() runs once per object, on the valid-id path,
                // right before the first word delta is read.
                if (instrs[i].OpCode == OpCodes.Call &&
                    instrs[i].Operand is MethodReference mr && mr.Name == "Clear" &&
                    mr.DeclaringType.Name == "WordList" &&
                    simField != null && getTopology != null && getMode != null &&
                    readField != null && uintVar != null) {
                    var il = getWords.Body.GetILProcessor();
                    Instruction skip = instrs[i + 1];
                    var seq = new[] {
                        il.Create(OpCodes.Ldarg_0),
                        il.Create(OpCodes.Ldfld, simField),
                        il.Create(OpCodes.Callvirt, getTopology),
                        il.Create(OpCodes.Ldc_I4_2),
                        il.Create(OpCodes.Bne_Un_S, skip),
                        il.Create(OpCodes.Ldarg_0),
                        il.Create(OpCodes.Ldfld, simField),
                        il.Create(OpCodes.Callvirt, getMode),
                        il.Create(OpCodes.Ldc_I4_1),
                        il.Create(OpCodes.Bne_Un_S, skip),
                        il.Create(OpCodes.Ldarg_1),
                        il.Create(OpCodes.Ldfld, readField),
                        il.Create(OpCodes.Callvirt, uintVar),
                        il.Create(OpCodes.Pop),
                    };
                    if (getWords.Body.MaxStackSize < 8) getWords.Body.MaxStackSize = 8;
                    Instruction prev = instrs[i];
                    foreach (var ins in seq) { il.InsertAfter(prev, ins); prev = ins; }
                    Console.WriteLine("[plugin] Patched StateReplicator.ReadObjectUpdate_GetWords to strip PluginVersion");
                    break;
                }
            }
        }

        // ReadObjectUpdate_ApplyData returns immediately unless IsClient,
        // so the headless Shared server never applied client object data:
        // SceneInfo/Physics/player structs stayed zeroed and a joining
        // guest received an empty, isolated scene. Apply data on server too.
        MethodDefinition applyData = repType?.Methods.FirstOrDefault(m => m.Name == "ReadObjectUpdate_ApplyData");
        if (applyData != null && applyData.HasBody) {
            var instrs = applyData.Body.Instructions;
            for (int i = 0; i + 2 < instrs.Count; i++) {
                if (instrs[i].OpCode == OpCodes.Callvirt &&
                    instrs[i].Operand is MethodReference mr && mr.Name == "get_IsClient" &&
                    (instrs[i + 1].OpCode == OpCodes.Brtrue || instrs[i + 1].OpCode == OpCodes.Brtrue_S) &&
                    instrs[i + 1].Operand is Instruction target &&
                    instrs[i + 2].OpCode == OpCodes.Ret) {
                    instrs[i + 1].OpCode = OpCodes.Pop;
                    instrs[i + 1].Operand = null;
                    instrs[i + 2].OpCode = OpCodes.Br;
                    instrs[i + 2].Operand = target;
                    Console.WriteLine("[plugin] Patched StateReplicator.ReadObjectUpdate_ApplyData to apply on server");
                    break;
                }
            }
        }

        // RecvContext.IsValidSenderForStateAuthority in the client build is
        // just "return Simulation.IsClient" (the cloud plugin validates
        // senders), so on the headless server every remote object create
        // (avatar, scene objects) was rejected and destroyed. Validate the
        // sender against the header state authority instead: exact SA,
        // MasterClient-owned, or unowned objects may be created by the
        // sending player in the plugin role.
        {
            TypeDefinition recvCtxType = simType?.NestedTypes.FirstOrDefault(t => t.Name == "RecvContext");
            MethodDefinition validSender = recvCtxType?.Methods.FirstOrDefault(m => m.Name == "IsValidSenderForStateAuthority");
            FieldDefinition recvPlayer = recvCtxType?.Fields.FirstOrDefault(f => f.Name == "Player");
            TypeDefinition prType3 = module.GetType("Fusion.PlayerRef");
            FieldDefinition prRaw3 = prType3?.Fields.FirstOrDefault(f => f.Name == "Raw");
            if (validSender != null && validSender.HasBody && recvPlayer != null && prRaw3 != null && validSender.Parameters.Count == 1) {
                var body = validSender.Body;
                body.Variables.Clear();
                body.ExceptionHandlers.Clear();
                body.Instructions.Clear();
                var il = body.GetILProcessor();
                Instruction ok = il.Create(OpCodes.Ldc_I4_1);
                il.Append(il.Create(OpCodes.Ldarg_0));
                il.Append(il.Create(OpCodes.Ldflda, recvPlayer));
                il.Append(il.Create(OpCodes.Ldfld, prRaw3));
                il.Append(il.Create(OpCodes.Ldarga_S, validSender.Parameters[0]));
                il.Append(il.Create(OpCodes.Ldfld, prRaw3));
                il.Append(il.Create(OpCodes.Beq, ok));
                il.Append(il.Create(OpCodes.Ldarga_S, validSender.Parameters[0]));
                il.Append(il.Create(OpCodes.Ldfld, prRaw3));
                il.Append(il.Create(OpCodes.Ldc_I4_M1));
                il.Append(il.Create(OpCodes.Beq, ok));
                il.Append(il.Create(OpCodes.Ldarga_S, validSender.Parameters[0]));
                il.Append(il.Create(OpCodes.Ldfld, prRaw3));
                il.Append(il.Create(OpCodes.Ldc_I4_0));
                il.Append(il.Create(OpCodes.Beq, ok));
                il.Append(il.Create(OpCodes.Ldc_I4_0));
                il.Append(il.Create(OpCodes.Ret));
                il.Append(ok);
                il.Append(il.Create(OpCodes.Ret));
                Console.WriteLine("[plugin] Patched RecvContext.IsValidSenderForStateAuthority for server role");
            }
        }

        // Diagnostics: log object applies / create attempts from clients.
        {
            MethodReference logApply = module.ImportReference(
                typeof(FusionRuntimeHooks).GetMethod(nameof(FusionRuntimeHooks.LogApply)));
            if (applyData != null && applyData.HasBody && logApply != null) {
                var il = applyData.Body.GetILProcessor();
                Instruction first = applyData.Body.Instructions[0];
                il.InsertBefore(first, il.Create(OpCodes.Ldarg_0));
                il.InsertBefore(first, il.Create(OpCodes.Ldarg_2));
                il.InsertBefore(first, il.Create(OpCodes.Ldarg_3));
                il.InsertBefore(first, il.Create(OpCodes.Call, logApply));
                Console.WriteLine("[plugin] Patched ApplyData log");
            }
            MethodReference logTry = module.ImportReference(
                typeof(FusionRuntimeHooks).GetMethod(nameof(FusionRuntimeHooks.LogTryCreate)));
            TypeDefinition netIdType = module.GetType("Fusion.NetworkId");
            FieldDefinition netIdRaw = netIdType?.Fields.FirstOrDefault(f => f.Name == "Raw");
            if (tryCreate != null && tryCreate.HasBody && logTry != null && netIdRaw != null) {
                var il = tryCreate.Body.GetILProcessor();
                Instruction first = tryCreate.Body.Instructions[0];
                il.InsertBefore(first, il.Create(OpCodes.Ldarga_S, tryCreate.Parameters[1]));
                il.InsertBefore(first, il.Create(OpCodes.Ldfld, netIdRaw));
                il.InsertBefore(first, il.Create(OpCodes.Call, logTry));
                Console.WriteLine("[plugin] Patched TryCreateNew log");
            }
        }

        {
            MethodDefinition createHdr = repType?.Methods.FirstOrDefault(m => m.Name == "CreateFromIncomingHeader");
            MethodReference logHdr = module.ImportReference(
                typeof(FusionRuntimeHooks).GetMethod(nameof(FusionRuntimeHooks.LogHeader)));
            TypeDefinition hdrType = module.GetType("Fusion.NetworkObjectHeader");
            FieldDefinition hdrId = hdrType?.Fields.FirstOrDefault(f => f.Name == "Id");
            FieldDefinition hdrWords = hdrType?.Fields.FirstOrDefault(f => f.Name == "WordCount");
            FieldDefinition hdrSa = hdrType?.Fields.FirstOrDefault(f => f.Name == "StateAuthority");
            FieldDefinition hdrFlags = hdrType?.Fields.FirstOrDefault(f => f.Name == "Flags");
            TypeDefinition netIdType2 = module.GetType("Fusion.NetworkId");
            FieldDefinition netIdRaw2 = netIdType2?.Fields.FirstOrDefault(f => f.Name == "Raw");
            TypeDefinition prType2 = module.GetType("Fusion.PlayerRef");
            FieldDefinition prRaw2 = prType2?.Fields.FirstOrDefault(f => f.Name == "Raw");
            if (createHdr != null && createHdr.HasBody && logHdr != null && hdrId != null && hdrWords != null && hdrSa != null && hdrFlags != null) {
                var il = createHdr.Body.GetILProcessor();
                Instruction first = createHdr.Body.Instructions[0];
                // arg2 is NetworkObjectHeader& ; Id is NetworkId, SA is PlayerRef
                il.InsertBefore(first, il.Create(OpCodes.Ldarg_2));
                il.InsertBefore(first, il.Create(OpCodes.Ldflda, hdrId));
                il.InsertBefore(first, il.Create(OpCodes.Ldfld, netIdRaw2));
                il.InsertBefore(first, il.Create(OpCodes.Ldarg_2));
                il.InsertBefore(first, il.Create(OpCodes.Ldfld, hdrWords));
                il.InsertBefore(first, il.Create(OpCodes.Ldarg_2));
                il.InsertBefore(first, il.Create(OpCodes.Ldflda, hdrSa));
                il.InsertBefore(first, il.Create(OpCodes.Ldfld, prRaw2));
                il.InsertBefore(first, il.Create(OpCodes.Ldarg_2));
                il.InsertBefore(first, il.Create(OpCodes.Ldfld, hdrFlags));
                il.InsertBefore(first, il.Create(OpCodes.Call, logHdr));
                // Scene objects send data-only updates (header WordCount
                // is not resent), so CreateFromIncomingHeader returned
                // null and the server discarded every scene-object update
                // (spawners/clock/progress never reached the guest, who
                // saw an empty store with no HUD). Allocate a relay meta
                // with a generous word count; the guest already has the
                // real scene meta and applies the forwarded data words.
                il.InsertBefore(first, il.Create(OpCodes.Ldarg_2));
                il.InsertBefore(first, il.Create(OpCodes.Ldfld, hdrWords));
                il.InsertBefore(first, il.Create(OpCodes.Brtrue, first));
                il.InsertBefore(first, il.Create(OpCodes.Ldarg_2));
                il.InsertBefore(first, il.Create(OpCodes.Ldc_I4, 8191));
                il.InsertBefore(first, il.Create(OpCodes.Stfld, hdrWords));
                // Scene relay metas must carry the sender as SA so the
                // no-echo rule does not bounce scene state back to its
                // authority (which flipped the host into guest flow).
                TypeDefinition recvCtxType2 = simType?.NestedTypes.FirstOrDefault(t => t.Name == "RecvContext");
                FieldDefinition recvPlayer2 = recvCtxType2?.Fields.FirstOrDefault(f => f.Name == "Player");
                if (recvPlayer2 != null) {
                    il.InsertBefore(first, il.Create(OpCodes.Ldarg_2));
                    il.InsertBefore(first, il.Create(OpCodes.Ldflda, hdrSa));
                    il.InsertBefore(first, il.Create(OpCodes.Ldfld, prRaw2));
                    il.InsertBefore(first, il.Create(OpCodes.Brtrue, first));
                    il.InsertBefore(first, il.Create(OpCodes.Ldarg_2));
                    il.InsertBefore(first, il.Create(OpCodes.Ldarg_1));
                    il.InsertBefore(first, il.Create(OpCodes.Ldfld, recvPlayer2));
                    il.InsertBefore(first, il.Create(OpCodes.Stfld, hdrSa));
                }
                Console.WriteLine("[plugin] Patched CreateFromIncomingHeader log + scene relay word count");
            }
        }

        {
            MethodDefinition createHdr2 = repType?.Methods.FirstOrDefault(m => m.Name == "CreateFromIncomingHeader");
            MethodReference logEx = module.ImportReference(
                typeof(FusionRuntimeHooks).GetMethod(nameof(FusionRuntimeHooks.LogCreateException)));
            if (createHdr2 != null && createHdr2.HasBody && logEx != null) {
                foreach (var handler in createHdr2.Body.ExceptionHandlers) {
                    Instruction hs = handler.HandlerStart;
                    if (hs != null && hs.Operand is VariableDefinition exVar) {
                        var il = createHdr2.Body.GetILProcessor();
                        il.InsertAfter(hs, il.Create(OpCodes.Call, logEx));
                        il.InsertAfter(hs, il.Create(OpCodes.Ldloc, exVar));
                        Console.WriteLine("[plugin] Patched CreateFromIncomingHeader exception log");
                        break;
                    }
                }
            }
        }

        // With client updates actually applied (above), the server must not
        // echo an object back to its state authority: the authority already
        // has the authoritative state, and receiving its own SceneInfo /
        // avatar data back as a remote update despawns the host avatar and
        // stalls scene attach ("Preparando la tienda..." forever). The cloud
        // plugin forwards to the other players only. Skip writes to the SA
        // connection in the server/plugin role (Shared topology, Server
        // mode); see FusionRuntimeHooks.ShouldSkipEcho for the exact rule.
        // WriteObject is the single funnel for structs and regular objects.
        {
            FieldDefinition simField = repType?.Fields.FirstOrDefault(f => f.Name == "_simulation");
            MethodDefinition getTopology = simType?.Methods.FirstOrDefault(m => m.Name == "get_Topology");
            MethodDefinition getMode = simType?.Methods.FirstOrDefault(m => m.Name == "get_Mode");
            TypeDefinition sendCtxType = simType?.NestedTypes.FirstOrDefault(t => t.Name == "SendContext");
            FieldDefinition sendPlayer = sendCtxType?.Fields.FirstOrDefault(f => f.Name == "Player");
            TypeDefinition playerRefType = module.GetType("Fusion.PlayerRef");
            MethodReference shouldSkip = module.ImportReference(
                typeof(FusionRuntimeHooks).GetMethod(nameof(FusionRuntimeHooks.ShouldSkipEcho)));
            MethodDefinition writeObject = repType?.Methods.FirstOrDefault(m =>
                m.Name == "WriteObject" && m.Parameters.Count == 3);
            if (simField != null && getTopology != null && getMode != null &&
                sendPlayer != null && playerRefType != null && shouldSkip != null &&
                writeObject != null && writeObject.HasBody) {
                if (writeObject.Body.MaxStackSize < 8) writeObject.Body.MaxStackSize = 8;
                var il = writeObject.Body.GetILProcessor();
                Instruction ok = writeObject.Body.Instructions[0];
                var seq = new[] {
                    il.Create(OpCodes.Ldarg_0),
                    il.Create(OpCodes.Ldfld, simField),
                    il.Create(OpCodes.Callvirt, getTopology),
                    il.Create(OpCodes.Ldc_I4_2),
                    il.Create(OpCodes.Bne_Un_S, ok),
                    il.Create(OpCodes.Ldarg_0),
                    il.Create(OpCodes.Ldfld, simField),
                    il.Create(OpCodes.Callvirt, getMode),
                    il.Create(OpCodes.Ldc_I4_1),
                    il.Create(OpCodes.Bne_Un_S, ok),
                    il.Create(OpCodes.Ldarg_0),
                    il.Create(OpCodes.Ldfld, simField),
                    il.Create(OpCodes.Ldarg_2),
                    il.Create(OpCodes.Ldarg_1),
                    il.Create(OpCodes.Ldfld, sendPlayer),
                    il.Create(OpCodes.Box, playerRefType),
                    il.Create(OpCodes.Call, shouldSkip),
                    il.Create(OpCodes.Brfalse_S, ok),
                    il.Create(OpCodes.Ldc_I4_0),
                    il.Create(OpCodes.Ret),
                };
                foreach (var ins in seq) il.InsertBefore(ok, ins);
                Console.WriteLine("[plugin] Patched StateReplicator.WriteObject to not echo to state authority");
            }
        }

        MethodDefinition rpcFwd = simType?.Methods.FirstOrDefault(m => m.Name == "get_IsForwardingUnregisteredRpcsEnabled");
        if (rpcFwd != null && rpcFwd.HasBody && rpcFwd.Body.Instructions.Count > 0 && rpcFwd.Body.Instructions[0].OpCode == OpCodes.Ldc_I4_0) {
            rpcFwd.Body.Instructions[0].OpCode = OpCodes.Ldc_I4_1;
            Console.WriteLine("[plugin] Enabled Simulation.IsForwardingUnregisteredRpcsEnabled");
        }

        MethodDefinition onMsgInt = simType?.Methods.FirstOrDefault(m => m.Name == "OnMessageInternal" && m.Parameters.Count == 3);
        if (onMsgInt != null && onMsgInt.HasBody) {
            TypeDefinition prType = module.GetType("Fusion.PlayerRef");
            FieldDefinition prRaw = prType?.Fields.FirstOrDefault(f => f.Name == "Raw");
            MethodReference spanToArray = module.ImportReference(typeof(Span<byte>).GetMethod("ToArray"));
            MethodReference compatHook = module.ImportReference(typeof(FusionRuntimeHooks).GetMethod(nameof(FusionRuntimeHooks.OnMessageInternalCompat)));
            if (prRaw != null && spanToArray != null && compatHook != null) {
                var body = onMsgInt.Body;
                body.Variables.Clear();
                body.ExceptionHandlers.Clear();
                var il = body.GetILProcessor();
                body.Instructions.Clear();
                il.Append(il.Create(OpCodes.Ldarg_0));
                il.Append(il.Create(OpCodes.Ldarga_S, onMsgInt.Parameters[0]));
                il.Append(il.Create(OpCodes.Ldfld, prRaw));
                il.Append(il.Create(OpCodes.Ldarg_2));
                il.Append(il.Create(OpCodes.Ldarga_S, onMsgInt.Parameters[2]));
                il.Append(il.Create(OpCodes.Call, spanToArray));
                il.Append(il.Create(OpCodes.Call, compatHook));
                il.Append(il.Create(OpCodes.Ret));
                Console.WriteLine("[plugin] Patched Simulation.OnMessageInternal for SharedMode internal messages");
            }
        }

        using var ms = new MemoryStream();
        rtAsm.Write(ms);
        return ms.ToArray();
    }

    public static byte[] BuildAdapters(byte[] patchedRuntime, byte[] patchedSockets, string managedDir) {
        using var resolver = new DefaultAssemblyResolver();
        resolver.AddSearchDirectory(managedDir);
        resolver.AddSearchDirectory(AppContext.BaseDirectory);
        using var rtAsm = AssemblyDefinition.ReadAssembly(new MemoryStream(patchedRuntime), new ReaderParameters { AssemblyResolver = resolver });
        using var skAsm = AssemblyDefinition.ReadAssembly(new MemoryStream(patchedSockets), new ReaderParameters { AssemblyResolver = resolver });

        var asmDef = AssemblyDefinition.CreateAssembly(
            new AssemblyNameDefinition("ReFixFusionAdapters", new Version(1, 0, 0, 0)),
            "ReFixFusionAdapters.dll",
            ModuleKind.Dll);
        var m = asmDef.MainModule;

        var rtMod = rtAsm.MainModule;
        var skMod = skAsm.MainModule;
        var simDef = rtMod.GetType("Fusion.Simulation");
        var cbIfaceDef = simDef.NestedTypes.First(t => t.Name == "ICallbacks");
        var prDef = rtMod.GetType("Fusion.PlayerRef");
        var netIdDef = rtMod.GetType("Fusion.NetworkId");
        var nocDef = rtMod.GetType("Fusion.NetworkObjectChange");
        var nomDef = rtMod.GetType("Fusion.NetworkObjectMeta");
        var scDef = rtMod.GetType("Fusion.SimulationConnection");
        var rtCfgDef = rtMod.GetType("Fusion.SimulationRuntimeConfig");
        var sockIfaceDef = skMod.GetType("Fusion.Sockets.INetSocket");
        var netAddrDef = skMod.GetType("Fusion.Sockets.NetAddress");

        var cbIfaceRef = m.ImportReference(cbIfaceDef);
        var sockIfaceRef = m.ImportReference(sockIfaceDef);
        var objCtor = m.ImportReference(typeof(object).GetConstructor(Type.EmptyTypes));

        var cbType = new TypeDefinition("ReFixFusionShared.Generated", "ReFixDynamicCallbacks",
            Mono.Cecil.TypeAttributes.Public | Mono.Cecil.TypeAttributes.Sealed | Mono.Cecil.TypeAttributes.Class,
            m.TypeSystem.Object);
        cbType.Interfaces.Add(new InterfaceImplementation(cbIfaceRef));
        var simField = new FieldDefinition("Sim", Mono.Cecil.FieldAttributes.Public, m.TypeSystem.Object);
        cbType.Fields.Add(simField);

        var cbCtor = new MethodDefinition(".ctor",
            Mono.Cecil.MethodAttributes.Public | Mono.Cecil.MethodAttributes.HideBySig | Mono.Cecil.MethodAttributes.SpecialName | Mono.Cecil.MethodAttributes.RTSpecialName,
            m.TypeSystem.Void);
        {
            var il = cbCtor.Body.GetILProcessor();
            il.Append(il.Create(OpCodes.Ldarg_0));
            il.Append(il.Create(OpCodes.Call, objCtor));
            il.Append(il.Create(OpCodes.Ret));
        }
        cbType.Methods.Add(cbCtor);

        var prRawField = m.ImportReference(prDef.Fields.First(f => f.Name == "Raw"));
        var prNoneGetter = m.ImportReference(prDef.Methods.First(x => x.Name == "get_None"));
        var hookJoined = m.ImportReference(typeof(FusionRuntimeHooks).GetMethod(nameof(FusionRuntimeHooks.NotifyPlayerJoined)));
        var hookLeft = m.ImportReference(typeof(FusionRuntimeHooks).GetMethod(nameof(FusionRuntimeHooks.NotifyPlayerLeft)));
        var hookSrvStart = m.ImportReference(typeof(FusionRuntimeHooks).GetMethod(nameof(FusionRuntimeHooks.NotifyServerStart)));
        var hookObjChanged = m.ImportReference(typeof(FusionRuntimeHooks).GetMethod(nameof(FusionRuntimeHooks.NotifyObjectChanged)));
        var nocIdField = m.ImportReference(nocDef.Fields.First(f => f.Name == "Id"));
        var nocPlayerField = m.ImportReference(nocDef.Fields.First(f => f.Name == "Player"));
        var nocTypeField = m.ImportReference(nocDef.Fields.First(f => f.Name == "ChangeType"));
        var netIdRawField = m.ImportReference(netIdDef.Fields.First(f => f.Name == "Raw"));

        foreach (var im in cbIfaceDef.Methods) {
            var impl = new MethodDefinition(im.Name,
                Mono.Cecil.MethodAttributes.Public | Mono.Cecil.MethodAttributes.Final | Mono.Cecil.MethodAttributes.HideBySig |
                Mono.Cecil.MethodAttributes.NewSlot | Mono.Cecil.MethodAttributes.Virtual,
                m.ImportReference(im.ReturnType));
            foreach (var p in im.Parameters) {
                impl.Parameters.Add(new ParameterDefinition(p.Name, p.Attributes, m.ImportReference(p.ParameterType)));
            }
            var il = impl.Body.GetILProcessor();

            if (im.Name == "PlayerJoined" && im.Parameters.Count == 1) {
                il.Append(il.Create(OpCodes.Ldarga_S, impl.Parameters[0]));
                il.Append(il.Create(OpCodes.Ldfld, prRawField));
                il.Append(il.Create(OpCodes.Call, hookJoined));
                il.Append(il.Create(OpCodes.Ret));
            } else if (im.Name == "PlayerLeft" && im.Parameters.Count == 1) {
                il.Append(il.Create(OpCodes.Ldarga_S, impl.Parameters[0]));
                il.Append(il.Create(OpCodes.Ldfld, prRawField));
                il.Append(il.Create(OpCodes.Call, hookLeft));
                il.Append(il.Create(OpCodes.Ret));
            } else if (im.Name == "OnServerStart") {
                il.Append(il.Create(OpCodes.Call, hookSrvStart));
                il.Append(il.Create(OpCodes.Ret));
            } else if (im.Name == "OnObjectChanged" && im.Parameters.Count == 1) {
                il.Append(il.Create(OpCodes.Ldarg_0));
                il.Append(il.Create(OpCodes.Ldfld, simField));
                il.Append(il.Create(OpCodes.Ldarg_1));
                il.Append(il.Create(OpCodes.Ldflda, nocIdField));
                il.Append(il.Create(OpCodes.Ldfld, netIdRawField));
                il.Append(il.Create(OpCodes.Ldarg_1));
                il.Append(il.Create(OpCodes.Ldflda, nocPlayerField));
                il.Append(il.Create(OpCodes.Ldfld, prRawField));
                il.Append(il.Create(OpCodes.Ldarg_1));
                il.Append(il.Create(OpCodes.Ldfld, nocTypeField));
                il.Append(il.Create(OpCodes.Call, hookObjChanged));
                il.Append(il.Create(OpCodes.Ret));
            } else if (im.ReturnType.FullName == "System.Void") {
                il.Append(il.Create(OpCodes.Ret));
            } else if (im.Name == "get_CanReceivePlayerJoinLeaveCallbacks" || im.Name == "OnStateAuthorityRequested") {
                // OnRemoteCreate/OnRemoteDestroy fall through to the bool
                // default (false): true means "runner handled it", which
                // asserts in CreateFromIncomingHeader and skips
                // DestroyStateObject, so the headless server never created
                // or destroyed remote object metas (avatar/scene objects).
                il.Append(il.Create(OpCodes.Ldc_I4_1));
                il.Append(il.Create(OpCodes.Ret));
            } else if (im.ReturnType.FullName == "Fusion.PlayerRef") {
                il.Append(il.Create(OpCodes.Call, prNoneGetter));
                il.Append(il.Create(OpCodes.Ret));
            } else if (im.ReturnType.FullName == "System.Boolean" || im.ReturnType.FullName == "System.Int32" || im.ReturnType.Resolve()?.IsEnum == true) {
                il.Append(il.Create(OpCodes.Ldc_I4_0));
                il.Append(il.Create(OpCodes.Ret));
            } else if (im.ReturnType.IsValueType) {
                var v = new VariableDefinition(m.ImportReference(im.ReturnType));
                impl.Body.Variables.Add(v);
                il.Append(il.Create(OpCodes.Ldloca_S, v));
                il.Append(il.Create(OpCodes.Initobj, v.VariableType));
                il.Append(il.Create(OpCodes.Ldloc, v));
                il.Append(il.Create(OpCodes.Ret));
            } else {
                il.Append(il.Create(OpCodes.Ldnull));
                il.Append(il.Create(OpCodes.Ret));
            }
            cbType.Methods.Add(impl);
        }
        m.Types.Add(cbType);

        var skType = new TypeDefinition("ReFixFusionShared.Generated", "ReFixDynamicSocket",
            Mono.Cecil.TypeAttributes.Public | Mono.Cecil.TypeAttributes.Sealed | Mono.Cecil.TypeAttributes.Class,
            m.TypeSystem.Object);
        skType.Interfaces.Add(new InterfaceImplementation(sockIfaceRef));
        var skCtor = new MethodDefinition(".ctor",
            Mono.Cecil.MethodAttributes.Public | Mono.Cecil.MethodAttributes.HideBySig | Mono.Cecil.MethodAttributes.SpecialName | Mono.Cecil.MethodAttributes.RTSpecialName,
            m.TypeSystem.Void);
        {
            var il = skCtor.Body.GetILProcessor();
            il.Append(il.Create(OpCodes.Ldarg_0));
            il.Append(il.Create(OpCodes.Call, objCtor));
            il.Append(il.Create(OpCodes.Ret));
        }
        skType.Methods.Add(skCtor);

        var netAddrRef = m.ImportReference(netAddrDef);
        var naFromActor = m.ImportReference(netAddrDef.Methods.First(x => x.Name == "FromActorId"));
        var naAny = m.ImportReference(netAddrDef.Methods.First(x => x.Name == "Any"));
        var naActorId = m.ImportReference(netAddrDef.Methods.First(x => x.Name == "get_ActorId"));
        var hookPoll = m.ImportReference(typeof(FusionRuntimeHooks).GetMethod(nameof(FusionRuntimeHooks.SocketPoll)));
        var hookRecv = m.ImportReference(typeof(FusionRuntimeHooks).GetMethod(nameof(FusionRuntimeHooks.SocketReceive)));
        var hookSend = m.ImportReference(typeof(FusionRuntimeHooks).GetMethod(nameof(FusionRuntimeHooks.SocketSend)));

        foreach (var im in sockIfaceDef.Methods) {
            var impl = new MethodDefinition(im.Name,
                Mono.Cecil.MethodAttributes.Public | Mono.Cecil.MethodAttributes.Final | Mono.Cecil.MethodAttributes.HideBySig |
                Mono.Cecil.MethodAttributes.NewSlot | Mono.Cecil.MethodAttributes.Virtual,
                m.ImportReference(im.ReturnType));
            foreach (var p in im.Parameters) {
                impl.Parameters.Add(new ParameterDefinition(p.Name, p.Attributes, m.ImportReference(p.ParameterType)));
            }
            var il = impl.Body.GetILProcessor();

            if (im.Name == "get_SupportsMultiThreading") {
                il.Append(il.Create(OpCodes.Ldc_I4_0));
                il.Append(il.Create(OpCodes.Ret));
            } else if (im.Name == "CanFragment") {
                il.Append(il.Create(OpCodes.Ldc_I4_1));
                il.Append(il.Create(OpCodes.Ret));
            } else if (im.Name == "Poll") {
                il.Append(il.Create(OpCodes.Call, hookPoll));
                il.Append(il.Create(OpCodes.Ret));
            } else if (im.Name == "Bind") {
                il.Append(il.Create(OpCodes.Ldc_I4_0));
                il.Append(il.Create(OpCodes.Call, naFromActor));
                il.Append(il.Create(OpCodes.Ret));
            } else if (im.Name == "Receive") {
                var vActor = new VariableDefinition(m.TypeSystem.Int32);
                var vLen = new VariableDefinition(m.TypeSystem.Int32);
                impl.Body.Variables.Add(vActor);
                impl.Body.Variables.Add(vLen);
                Instruction skipAddr = il.Create(OpCodes.Ldloc, vLen);
                il.Append(il.Create(OpCodes.Ldloca_S, vActor));
                il.Append(il.Create(OpCodes.Ldarg_3));
                il.Append(il.Create(OpCodes.Ldarg_S, impl.Parameters[3]));
                il.Append(il.Create(OpCodes.Call, hookRecv));
                il.Append(il.Create(OpCodes.Stloc, vLen));
                il.Append(il.Create(OpCodes.Ldloc, vLen));
                il.Append(il.Create(OpCodes.Ldc_I4_0));
                il.Append(il.Create(OpCodes.Ble_S, skipAddr));
                il.Append(il.Create(OpCodes.Ldarg_2));
                il.Append(il.Create(OpCodes.Ldloc, vActor));
                il.Append(il.Create(OpCodes.Call, naFromActor));
                il.Append(il.Create(OpCodes.Stobj, netAddrRef));
                il.Append(skipAddr);
                il.Append(il.Create(OpCodes.Ret));
            } else if (im.Name == "Send") {
                il.Append(il.Create(OpCodes.Ldarg_2));
                il.Append(il.Create(OpCodes.Call, naActorId));
                il.Append(il.Create(OpCodes.Ldarg_3));
                il.Append(il.Create(OpCodes.Ldarg_S, impl.Parameters[3]));
                il.Append(il.Create(OpCodes.Ldarg_S, impl.Parameters[4]));
                il.Append(il.Create(OpCodes.Call, hookSend));
                il.Append(il.Create(OpCodes.Ret));
            } else if (im.ReturnType.FullName == "System.Void") {
                il.Append(il.Create(OpCodes.Ret));
            } else if (im.ReturnType.IsValueType) {
                var v = new VariableDefinition(m.ImportReference(im.ReturnType));
                impl.Body.Variables.Add(v);
                il.Append(il.Create(OpCodes.Ldloca_S, v));
                il.Append(il.Create(OpCodes.Initobj, v.VariableType));
                il.Append(il.Create(OpCodes.Ldloc, v));
                il.Append(il.Create(OpCodes.Ret));
            } else {
                il.Append(il.Create(OpCodes.Ldnull));
                il.Append(il.Create(OpCodes.Ret));
            }
            skType.Methods.Add(impl);
        }
        m.Types.Add(skType);

        // Mutate MasterClient / SceneInfo / PhysicsInfo ref structs directly to avoid boxing value-type writes.
        var helperType = new TypeDefinition("ReFixFusionShared.Generated", "ReFixRuntimeHelper",
            Mono.Cecil.TypeAttributes.Public | Mono.Cecil.TypeAttributes.Abstract | Mono.Cecil.TypeAttributes.Sealed,
            m.TypeSystem.Object);

        var simRef = m.ImportReference(simDef);
        var hasRtCfg = m.ImportReference(simDef.Methods.First(x => x.Name == "get_HasRuntimeConfig"));
        var rtCfgRefGetter = m.ImportReference(simDef.Methods.First(x => x.Name == "get_RuntimeConfigRef"));
        var rtCfgMasterField = m.ImportReference(rtCfgDef.Fields.First(f => f.Name == "MasterClient"));
        var prFromIndex = m.ImportReference(prDef.Methods.First(x => x.Name == "FromIndex"));
        var prMasterGetter = m.ImportReference(prDef.Methods.First(x => x.Name == "get_MasterClient"));
        var prIsNoneGetter = m.ImportReference(prDef.Methods.First(x => x.Name == "get_IsNone"));
        var prOpIneq = m.ImportReference(prDef.Methods.First(x => x.Name == "op_Inequality"));
        var tryGetMeta = m.ImportReference(simDef.Methods.First(x => x.Name == "TryGetMeta"));
        var sceneInfoGetter = m.ImportReference(netIdDef.Methods.First(x => x.Name == "get_SceneInfo"));
        var physicsInfoGetter = m.ImportReference(netIdDef.Methods.First(x => x.Name == "get_PhysicsInfo"));
        var runtimeConfigGetter = m.ImportReference(netIdDef.Methods.First(x => x.Name == "get_RuntimeConfig"));
        var metaStateAuthGet = m.ImportReference(nomDef.Methods.First(x => x.Name == "get_StateAuthority"));
        var metaStateAuthSet = m.ImportReference(nomDef.Methods.First(x => x.Name == "set_StateAuthority"));

        var setMaster = new MethodDefinition("SetMasterClient",
            Mono.Cecil.MethodAttributes.Public | Mono.Cecil.MethodAttributes.Static | Mono.Cecil.MethodAttributes.HideBySig,
            m.TypeSystem.Boolean);
        setMaster.Parameters.Add(new ParameterDefinition("sim", Mono.Cecil.ParameterAttributes.None, simRef));
        setMaster.Parameters.Add(new ParameterDefinition("masterActor", Mono.Cecil.ParameterAttributes.None, m.TypeSystem.Int32));
        {
            var vCfg = new VariableDefinition(new ByReferenceType(m.ImportReference(rtCfgDef)));
            var vMaster = new VariableDefinition(m.ImportReference(prDef));
            setMaster.Body.Variables.Add(vCfg);
            setMaster.Body.Variables.Add(vMaster);
            var il = setMaster.Body.GetILProcessor();
            Instruction retFalse = il.Create(OpCodes.Ldc_I4_0);
            Instruction retTrue = il.Create(OpCodes.Ldc_I4_1);
            il.Append(il.Create(OpCodes.Ldarg_0));
            il.Append(il.Create(OpCodes.Callvirt, hasRtCfg));
            il.Append(il.Create(OpCodes.Brfalse_S, retFalse));
            il.Append(il.Create(OpCodes.Ldarg_0));
            il.Append(il.Create(OpCodes.Callvirt, rtCfgRefGetter));
            il.Append(il.Create(OpCodes.Stloc_0));
            il.Append(il.Create(OpCodes.Ldarg_1));
            il.Append(il.Create(OpCodes.Call, prFromIndex));
            il.Append(il.Create(OpCodes.Stloc_1));
            il.Append(il.Create(OpCodes.Ldloc_0));
            il.Append(il.Create(OpCodes.Ldfld, rtCfgMasterField));
            il.Append(il.Create(OpCodes.Ldloc_1));
            il.Append(il.Create(OpCodes.Call, prOpIneq));
            il.Append(il.Create(OpCodes.Brfalse_S, retFalse));
            il.Append(il.Create(OpCodes.Ldloc_0));
            il.Append(il.Create(OpCodes.Ldloc_1));
            il.Append(il.Create(OpCodes.Stfld, rtCfgMasterField));
            il.Append(retTrue);
            il.Append(il.Create(OpCodes.Ret));
            il.Append(retFalse);
            il.Append(il.Create(OpCodes.Ret));
        }
        helperType.Methods.Add(setMaster);

        var ensureAuth = new MethodDefinition("EnsureInternalAuthority",
            Mono.Cecil.MethodAttributes.Public | Mono.Cecil.MethodAttributes.Static | Mono.Cecil.MethodAttributes.HideBySig,
            m.TypeSystem.Void);
        ensureAuth.Parameters.Add(new ParameterDefinition("sim", Mono.Cecil.ParameterAttributes.None, simRef));
        {
            var vMeta = new VariableDefinition(m.ImportReference(nomDef));
            var vPr = new VariableDefinition(m.ImportReference(prDef));
            ensureAuth.Body.Variables.Add(vMeta);
            ensureAuth.Body.Variables.Add(vPr);
            var il = ensureAuth.Body.GetILProcessor();

            void EmitFix(MethodReference idGetter) {
                Instruction skip = il.Create(OpCodes.Nop);
                il.Append(il.Create(OpCodes.Ldarg_0));
                il.Append(il.Create(OpCodes.Call, idGetter));
                il.Append(il.Create(OpCodes.Ldloca_S, vMeta));
                il.Append(il.Create(OpCodes.Callvirt, tryGetMeta));
                il.Append(il.Create(OpCodes.Brfalse_S, skip));
                il.Append(il.Create(OpCodes.Ldloc_0));
                il.Append(il.Create(OpCodes.Callvirt, metaStateAuthGet));
                il.Append(il.Create(OpCodes.Stloc_1));
                il.Append(il.Create(OpCodes.Ldloca_S, vPr));
                il.Append(il.Create(OpCodes.Call, prIsNoneGetter));
                il.Append(il.Create(OpCodes.Brfalse_S, skip));
                il.Append(il.Create(OpCodes.Ldloc_0));
                il.Append(il.Create(OpCodes.Call, prMasterGetter));
                il.Append(il.Create(OpCodes.Callvirt, metaStateAuthSet));
                il.Append(skip);
            }
            EmitFix(sceneInfoGetter);
            EmitFix(physicsInfoGetter);
            // RuntimeConfig: TryCreateNew on the client returns null when the
            // header StateAuthority equals the envelope sender player (None or
            // the master client itself). Point it at a non-sender player.
            {
                Instruction skip = il.Create(OpCodes.Nop);
                il.Append(il.Create(OpCodes.Ldarg_0));
                il.Append(il.Create(OpCodes.Call, runtimeConfigGetter));
                il.Append(il.Create(OpCodes.Ldloca_S, vMeta));
                il.Append(il.Create(OpCodes.Callvirt, tryGetMeta));
                il.Append(il.Create(OpCodes.Brfalse_S, skip));
                il.Append(il.Create(OpCodes.Ldloc_0));
                il.Append(il.Create(OpCodes.Ldc_I4_3));
                il.Append(il.Create(OpCodes.Call, prFromIndex));
                il.Append(il.Create(OpCodes.Callvirt, metaStateAuthSet));
                il.Append(skip);
            }
            il.Append(il.Create(OpCodes.Ret));
        }
        helperType.Methods.Add(ensureAuth);

        // Populate RuntimeConfig struct data (ServerMode/TickRate/Topology/...).
        // The meta is pre-created by the Simulation ctor, so
        // SpawnRuntimeConfiguration throws "id already exists" and the struct
        // stays zeroed; clients then reject the object update (WordCount 0)
        // and never tick.
        var serverDef = simDef.NestedTypes.First(t => t.Name == "Server");
        var createRtCfg = m.ImportReference(serverDef.Methods.First(x => x.Name == "CreateRuntimeConfiguration"));
        var rtCfgServerModeField = m.ImportReference(rtCfgDef.Fields.First(f => f.Name == "ServerMode"));
        var populateRtCfg = new MethodDefinition("PopulateRuntimeConfig",
            Mono.Cecil.MethodAttributes.Public | Mono.Cecil.MethodAttributes.Static | Mono.Cecil.MethodAttributes.HideBySig,
            m.TypeSystem.Boolean);
        populateRtCfg.Parameters.Add(new ParameterDefinition("sim", Mono.Cecil.ParameterAttributes.None, simRef));
        {
            var il = populateRtCfg.Body.GetILProcessor();
            Instruction retFalse = il.Create(OpCodes.Ldc_I4_0);
            Instruction retTrue = il.Create(OpCodes.Ldc_I4_1);
            il.Append(il.Create(OpCodes.Ldarg_0));
            il.Append(il.Create(OpCodes.Callvirt, hasRtCfg));
            il.Append(il.Create(OpCodes.Brfalse_S, retFalse));
            il.Append(il.Create(OpCodes.Ldarg_0));
            il.Append(il.Create(OpCodes.Callvirt, rtCfgRefGetter));
            il.Append(il.Create(OpCodes.Ldfld, rtCfgServerModeField));
            il.Append(il.Create(OpCodes.Brtrue_S, retFalse));
            il.Append(il.Create(OpCodes.Ldarg_0));
            il.Append(il.Create(OpCodes.Callvirt, rtCfgRefGetter));
            il.Append(il.Create(OpCodes.Ldarg_0));
            il.Append(il.Create(OpCodes.Castclass, m.ImportReference(serverDef)));
            il.Append(il.Create(OpCodes.Callvirt, createRtCfg));
            il.Append(il.Create(OpCodes.Stobj, m.ImportReference(rtCfgDef)));
            il.Append(retTrue);
            il.Append(il.Create(OpCodes.Ret));
            il.Append(retFalse);
            il.Append(il.Create(OpCodes.Ret));
        }
        helperType.Methods.Add(populateRtCfg);


        m.Types.Add(helperType);

        using var ms = new MemoryStream();
        asmDef.Write(ms);
        return ms.ToArray();
    }
}

static unsafe class DynamicFusionServer {
    const double EmulatorSilenceTimeoutSeconds = 15;
    const BindingFlags AnyFlags = BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Instance | BindingFlags.Static;

    [DllImport("winmm.dll")] static extern uint timeBeginPeriod(uint period);

    [MethodImpl(MethodImplOptions.NoInlining)]
    public static int Run(int port, string managedDir) {
        var ctx = new FusionDynamicContext(managedDir);
        string rtPath = File.Exists(Path.Combine(managedDir, "Fusion.Runtime.dll"))
            ? Path.Combine(managedDir, "Fusion.Runtime.dll")
            : Path.Combine(AppContext.BaseDirectory, "Fusion.Runtime.dll");
        string skPath = File.Exists(Path.Combine(managedDir, "Fusion.Sockets.dll"))
            ? Path.Combine(managedDir, "Fusion.Sockets.dll")
            : Path.Combine(AppContext.BaseDirectory, "Fusion.Sockets.dll");

        byte[] rtBytes = DynamicFusionPatcher.PatchRuntime(rtPath, managedDir);
        byte[] skBytes = DynamicFusionPatcher.PatchSockets(skPath, managedDir);
        Assembly fusionRt = ctx.LoadFromAssemblyName(new AssemblyName("Fusion.Runtime"));
        Assembly fusionSk = ctx.LoadFromAssemblyName(new AssemblyName("Fusion.Sockets"));
        Assembly fusionLog = ctx.LoadFromAssemblyName(new AssemblyName("Fusion.Log"));
        byte[] adapterBytes = DynamicFusionPatcher.BuildAdapters(rtBytes, skBytes, managedDir);
        Assembly adapters = ctx.LoadFromStream(new MemoryStream(adapterBytes));

        Type logType = fusionLog.GetType("Fusion.Log");
        Type logLevelType = fusionLog.GetType("Fusion.LogLevel");
        MethodInfo logInit = (logType != null && logLevelType != null)
            ? logType.GetMethod("InitializeForConsole", BindingFlags.Public | BindingFlags.Static, null, new[] { logLevelType }, null)
            : null;
        if (logInit != null && logLevelType != null) {
            logInit.Invoke(null, new object[] { Enum.Parse(logLevelType, "Info") });
        }

        timeBeginPeriod(1);

        using var bridge = new Bridge(port);
        var session = new Session(bridge, fusionRt, fusionSk, adapters);
        bridge.SendSignal(Bridge.Hello);
        Console.WriteLine($"[server] ReFix Dynamic Fusion Shared server up (Fusion {fusionRt.GetName().Version}), emulator port {port}");

        var silence = Stopwatch.StartNew();
        while (silence.Elapsed.TotalSeconds < EmulatorSilenceTimeoutSeconds) {
            while (bridge.Receive() is ArraySegment<byte> msg) {
                silence.Restart();
                try { if (!session.Dispatch(msg)) return 0; }
                catch (Exception e) { Console.WriteLine($"[server] dispatch failed: {e}"); }
            }
            try {
                session.Update();
            } catch (Exception e) {
                Console.WriteLine($"[server] update failed: {e}");
            }
            Thread.Sleep(1);
        }
        Console.WriteLine("[server] emulator went silent, exiting");
        return 0;
    }

    sealed class Session {
        readonly Bridge _bridge;
        readonly Assembly _rt;
        readonly Assembly _sk;
        readonly Assembly _adapters;
        readonly Queue<(int actor, byte[] packet)> _incoming = new Queue<(int, byte[])>();
        readonly Dictionary<int, byte[]> _players = new Dictionary<int, byte[]>();
        readonly Stopwatch _clock = Stopwatch.StartNew();

        object _sim;
        object _callbacks;
        int _masterActor;
        double _lastUpdate;
        int _inCount;
        int _outCount;
        double _nextDiag;

        // Cached reflection descriptors
        readonly Type _simType;
        readonly Type _playerRefType;
        readonly Type _netIdType;
        readonly Type _netAddrType;
        readonly Type _nocMetaType;
        readonly Type _simConnType;
        readonly MethodInfo _mSimUpdate;
        readonly MethodInfo _mRegMapping;
        readonly MethodInfo _mPlayerFromIndex;
        readonly MethodInfo _mPlayerFromRaw;
        readonly MethodInfo _mPlayerFromEncoded;
        readonly MethodInfo _mAddrFromActor;
        readonly MethodInfo _mDisconnect;
        readonly MethodInfo _mTryGetConnForPlayer;
        readonly MethodInfo _mConn2Player;
        readonly MethodInfo _mPlayerValid;
        readonly MethodInfo _mSetPlayerObj;
        readonly MethodInfo _mTryGetMeta;
        readonly MethodInfo _mGetObjData;
        readonly MethodInfo _mAddInterested;
        readonly MethodInfo _mRemInterested;
        readonly MethodInfo _mSetMasterHelper;
        readonly MethodInfo _mEnsureAuthHelper;
        readonly MethodInfo _mPopulateRtCfgHelper;
        object _rtCfgMeta;
        double _joinMarkStart;
        double _ackLagUntil;
        double _nextActorFix;
        double _ackRewindUntil;
        bool _allocSigLogged;
        int _ackLagApplied = -1;
        double _joinMarkUntil;
        double _nextJoinMark;
        readonly FieldInfo _fMetaLookup;
        readonly FieldInfo _fConnLastAck;
        readonly FieldInfo _fTickRaw;
        readonly FieldInfo _fHeaderFlags;
        readonly PropertyInfo _pMetaStateAuth;
        readonly PropertyInfo _pMetaIsStruct;
        readonly PropertyInfo _pMetaId;
        readonly PropertyInfo _pMetaHeader;
        readonly PropertyInfo _pPlayerIsNone;
        readonly PropertyInfo _pSimConns;

        public Session(Bridge bridge, Assembly rt, Assembly sk, Assembly adapters) {
            _bridge = bridge;
            _rt = rt;
            _sk = sk;
            _adapters = adapters;

            _simType = _rt.GetType("Fusion.Simulation");
            _playerRefType = _rt.GetType("Fusion.PlayerRef");
            _netIdType = _rt.GetType("Fusion.NetworkId");
            _netAddrType = _sk.GetType("Fusion.Sockets.NetAddress");
            _nocMetaType = _rt.GetType("Fusion.NetworkObjectMeta");
            _simConnType = _rt.GetType("Fusion.SimulationConnection");

            _mSimUpdate = _simType.GetMethod("Update", AnyFlags, null, new[] { typeof(double) }, null);
            _mRegMapping = _simType.GetMethod("RegisterUniqueIdPlayerMapping", AnyFlags);
            _mPlayerFromIndex = _playerRefType.GetMethod("FromIndex", BindingFlags.Public | BindingFlags.Static);
            _mPlayerFromRaw = _playerRefType.GetMethod("FromRaw", BindingFlags.Public | BindingFlags.Static);
            _mPlayerFromEncoded = _playerRefType.GetMethod("FromEncoded", BindingFlags.Public | BindingFlags.Static);
            _mAddrFromActor = _netAddrType.GetMethod("FromActorId", BindingFlags.Public | BindingFlags.Static);
            Type srvType = _rt.GetType("Fusion.Simulation+Server");
            _mDisconnect = srvType?.GetMethod("Disconnect", AnyFlags, null, new[] { _netAddrType }, null);
            _mTryGetConnForPlayer = _simType.GetMethod("TryGetSimulationConnectionForPlayer", AnyFlags);
            _mConn2Player = _simType.GetMethod("Connection2Player", AnyFlags, null, new[] { _simConnType }, null);
            _mPlayerValid = _simType.GetMethod("PlayerValid", AnyFlags);
            _mSetPlayerObj = _simType.GetMethod("SetPlayerObjectId", AnyFlags);
            _mTryGetMeta = _simType.GetMethod("TryGetMeta", AnyFlags);
            _mGetObjData = _simConnType.GetMethod("GetObjectData", AnyFlags);
            _mAddInterested = _simConnType.GetMethod("AddAlwaysInterested", AnyFlags);
            _mRemInterested = _simConnType.GetMethod("RemoveAlwaysInterested", AnyFlags);

            Type helperType = _adapters.GetType("ReFixFusionShared.Generated.ReFixRuntimeHelper");
            _mSetMasterHelper = helperType.GetMethod("SetMasterClient", BindingFlags.Public | BindingFlags.Static);
            _mEnsureAuthHelper = helperType.GetMethod("EnsureInternalAuthority", BindingFlags.Public | BindingFlags.Static);
            _mPopulateRtCfgHelper = helperType.GetMethod("PopulateRuntimeConfig", BindingFlags.Public | BindingFlags.Static);

            _fMetaLookup = _simType.GetField("_metaLookup", AnyFlags);
            _fConnLastAck = _simConnType.GetField("_latestTickAcknowledged", AnyFlags);
            _fTickRaw = (_fConnLastAck != null && _fConnLastAck.FieldType != typeof(int))
                ? _fConnLastAck.FieldType.GetField("Raw", AnyFlags)
                : null;
            _pMetaStateAuth = _nocMetaType.GetProperty("StateAuthority", AnyFlags);
            _pMetaIsStruct = _nocMetaType.GetProperty("IsStruct", AnyFlags);
            _pMetaId = _nocMetaType.GetProperty("Id", AnyFlags);
            _pMetaHeader = _nocMetaType.GetProperty("Header", AnyFlags);
            _fHeaderFlags = _rt.GetType("Fusion.NetworkObjectHeader").GetField("Flags", AnyFlags);
            _pPlayerIsNone = _playerRefType.GetProperty("IsNone", AnyFlags);
            _pSimConns = _simType.GetProperty("Connections", AnyFlags);

            FusionRuntimeHooks.SocketPollHandler = () => _incoming.Count > 0;
            FusionRuntimeHooks.SocketReceiveHandler = (pActor, buf, len) => {
                if (_incoming.Count == 0) return 0;
                var (actor, packet) = _incoming.Peek();
                if (packet.Length > len) return 0;
                _incoming.Dequeue();
                *(int*)pActor = actor;
                fixed (byte* src = packet) Buffer.MemoryCopy(src, (void*)buf, len, packet.Length);
                return packet.Length;
            };
            FusionRuntimeHooks.SocketSendHandler = (actor, buf, len, reliable) => {
                bool shouldBeReliable = reliable; // respect Fusion's delivery mode: forcing reliable ch1 is acked by Photon but never dispatched to Fusion in PC Store Together
                _bridge.SendData(actor, (byte*)buf, len, shouldBeReliable);
                _outCount++;
                return len;
            };
            FusionRuntimeHooks.PlayerJoinedHandler = OnPlayerJoined;
            FusionRuntimeHooks.PlayerLeftHandler = raw => {
                Console.WriteLine($"[server] Player({raw}) left");
                CleanupLeftPlayer(raw);
            };
            FusionRuntimeHooks.ServerStartHandler = OnServerStart;
            FusionRuntimeHooks.ObjectChangedHandler = OnObjectChanged;
            FusionRuntimeHooks.InternalMessageHandler = OnMessageInternal;
        }

        public bool Dispatch(ArraySegment<byte> msg) {
            byte kind = msg[0];
            switch (kind) {
                case Bridge.Config when msg.Count >= 5:
                    bool wasRunning = _sim != null;
                    Start(Bridge.Utf8(msg, 5), Bridge.Int(msg, 1));
                    if (!wasRunning && _sim != null) _bridge.SendSignal(Bridge.Running);
                    break;
                case Bridge.Join when msg.Count >= 13:
                    AddPlayer(Bridge.Int(msg, 1), msg.Slice(5, 8).ToArray());
                    break;
                case Bridge.Leave when msg.Count >= 5:
                    RemovePlayer(Bridge.Int(msg, 1));
                    break;
                case Bridge.Master when msg.Count >= 5:
                    _masterActor = Bridge.Int(msg, 1);
                    break;
                case Bridge.Data when msg.Count > 6: {
                    byte[] pkt = msg.Slice(6).ToArray();
                    _incoming.Enqueue((Bridge.Int(msg, 1), pkt));
                    _inCount++;
                    break;
                }
                case Bridge.Quit:
                    Console.WriteLine("[server] quit requested");
                    return false;
            }
            return true;
        }

        void Start(string configJson, int maxPlayers) {
            if (_sim != null) return;
            Type npcType = _rt.GetType("Fusion.NetworkProjectConfig");
            Type topologiesType = _rt.GetType("Fusion.Topologies");
            Type simModesType = _rt.GetType("Fusion.SimulationModes");
            Type simArgsType = _rt.GetType("Fusion.SimulationArgs");
            Type serverType = _rt.GetType("Fusion.Simulation+Server");
            Type runnerType = _rt.GetType("Fusion.NetworkRunner");

            object config = UnityJson.FromJson(configJson, npcType);
            try {
                object heap = npcType.GetField("Heap", AnyFlags)?.GetValue(config);
                // Scene relay metas can be large (word indices > 8000);
                // give the headless heap bigger pages than the client.
                if (heap != null) {
                    var fShift = heap.GetType().GetField("PageShift", AnyFlags);
                    var fCount = heap.GetType().GetField("PageCount", AnyFlags);
                    if (fShift != null && Convert.ToInt32(fShift.GetValue(heap)) < 17) {
                        fShift.SetValue(heap, Enum.ToObject(fShift.FieldType, 17));
                        if (fCount != null) fCount.SetValue(heap, 256);
                        Console.WriteLine("[server] heap page shift raised for scene relay metas");
                    }
                }
            } catch (Exception ex) { Console.WriteLine($"[server] heap setup failed: {ex.Message}"); }
            FieldInfo fSimCfg = npcType.GetField("Simulation", AnyFlags);
            object simCfg = fSimCfg.GetValue(config);
            FieldInfo fPCount = simCfg.GetType().GetField("PlayerCount", AnyFlags);
            int pCount = (int)fPCount.GetValue(simCfg);
            if (pCount <= 0) fPCount.SetValue(simCfg, Math.Max(maxPlayers, 1));
            FieldInfo fTopo = simCfg.GetType().GetField("Topology", AnyFlags);
            fTopo.SetValue(simCfg, Enum.Parse(topologiesType, "Shared"));


            object runner = RuntimeHelpers.GetUninitializedObject(runnerType);
            runnerType.GetField("OnGameStartedInvoked", AnyFlags)?.SetValue(runner, true);

            object cb = Activator.CreateInstance(_adapters.GetType("ReFixFusionShared.Generated.ReFixDynamicCallbacks"));
            object sock = Activator.CreateInstance(_adapters.GetType("ReFixFusionShared.Generated.ReFixDynamicSocket"));

            object args = Activator.CreateInstance(simArgsType);
            simArgsType.GetField("Mode", AnyFlags).SetValue(args, Enum.Parse(simModesType, "Server"));
            simArgsType.GetField("Address", AnyFlags).SetValue(args, _mAddrFromActor.Invoke(null, new object[] { 0 }));
            simArgsType.GetField("Socket", AnyFlags).SetValue(args, sock);
            simArgsType.GetField("Config", AnyFlags).SetValue(args, config);
            simArgsType.GetField("Callbacks", AnyFlags).SetValue(args, cb);

            _sim = Activator.CreateInstance(serverType, args);
            // RuntimeConfig is spawned on first tick (OnServerStart): spawning
            // it here creates the id before struct replication is ready.
            cb.GetType().GetField("Sim").SetValue(cb, _sim);
            _callbacks = cb;
            _simType.GetField("Runner", AnyFlags)?.SetValue(_sim, runner);
            runnerType.GetField("_simulation", AnyFlags)?.SetValue(runner, _sim);

            foreach (var (actor, uid) in _players) {
                object pRef = _mPlayerFromIndex.Invoke(null, new object[] { actor });
                _mRegMapping.Invoke(_sim, new[] { actor, uid, pRef });
            }
            _lastUpdate = _clock.Elapsed.TotalSeconds;
            Console.WriteLine($"[server] Dynamic Shared simulation started (players {fPCount.GetValue(simCfg)})");
        }

        void AddPlayer(int actor, byte[] uniqueId) {
            _players[actor] = uniqueId;
            if (_sim != null) {
                object pRef = _mPlayerFromIndex.Invoke(null, new object[] { actor });
                _mRegMapping.Invoke(_sim, new[] { actor, uniqueId, pRef });
            }
            Console.WriteLine($"[server] actor {actor} registered");
        }

        void RemovePlayer(int actor) {
            // PlayerRef raw is actor + 1 in this emulator (actor 1 -> Player(2)).
            CleanupLeftPlayer(actor + 1);
            _players.Remove(actor);
            if (_sim != null && _mDisconnect != null) {
                object addr = _mAddrFromActor.Invoke(null, new object[] { actor });
                _mDisconnect.Invoke(_sim, new[] { addr });
            }
            Console.WriteLine($"[server] actor {actor} left");
        }

        bool IsConnectionUnacknowledged(int actorId) {
            if (_sim == null || _mTryGetConnForPlayer == null || _fConnLastAck == null) return false;
            object pRef = _mPlayerFromIndex.Invoke(null, new object[] { actorId });
            object[] callArgs = { pRef, null };
            bool ok = (bool)_mTryGetConnForPlayer.Invoke(_sim, callArgs);
            if (!ok || callArgs[1] == null) return true;
            object val = _fConnLastAck.GetValue(callArgs[1]);
            if (val == null) return true;
            if (val is int iv) return iv == 0;
            if (_fTickRaw != null) return (int)_fTickRaw.GetValue(val) == 0;
            return Convert.ToInt32(val) == 0;
        }

        public void Update() {
            if (_sim == null) return;
            double now = _clock.Elapsed.TotalSeconds;
            double dt = now - _lastUpdate;
            if (dt <= 0) return;
            _lastUpdate = now;
            if (_rtCfgMeta == null && _fMetaLookup?.GetValue(_sim) is System.Collections.IDictionary cfgLookup) {
                // OnPlayerJoined can fire before the RuntimeConfig meta exists;
                // without marking it changed it is never sent and the client
                // never starts ticking ("Conectando..." forever).
                foreach (object meta in cfgLookup.Values) {
                    if ((_pMetaId.GetValue(meta)?.ToString() ?? "").Contains("RuntimeConfig")) {
                        _rtCfgMeta = meta;
                        break;
                    }
                }
            }
            // On a later join, briefly rewind acks with an empty mask:
            // objects spawned before the connection settled (e.g. the
            // host avatar) have header change ticks older than the
            // client's acked base tick and are never resent. Marking a
            // window of packets lost rewinds the client's acked tick so
            // it resends full object state including headers.
            bool rewind = now < _ackRewindUntil;
            int ackLag = rewind ? 512 : now < _ackLagUntil ? 96 : 8;
            long ackMask = rewind ? 0 : -1;
            if (ackLag != _ackLagApplied) {
                _ackLagApplied = ackLag;
                FusionRuntimeHooks.AckLagPackets = ackLag;
                FusionRuntimeHooks.AckMaskValue = ackMask;
                Console.WriteLine($"[server] ack lag now {ackLag} packets mask={ackMask}");
            }
            if (now >= _nextActorFix) {
                _nextActorFix = now + 1;
                FixPlayerStructActors();
                SynthesizePlayerObjectHeaders();
            }
            if (_rtCfgMeta != null) {
                MarkAllWordsChangedPlain(_sim, _rtCfgMeta);
            }
            if (now >= _joinMarkStart && now < _joinMarkUntil && now >= _nextJoinMark && _fMetaLookup?.GetValue(_sim) is System.Collections.IDictionary joinLookup) {
                // Pre-existing objects/structs have old ChangedTick and are
                // never written to a joining client whose base tick is
                // current; re-mark all data words briefly after join so the
                // guest receives the full authoritative state (SceneInfo,
                // player data, avatar, store objects). Throttled to 1s.
                _nextJoinMark = now + 1;
                foreach (object meta in joinLookup.Values) {
                    MarkAllWordsChangedPlain(_sim, meta, skipWords: 1);
                }
            }
            _mSimUpdate.Invoke(_sim, new object[] { dt });
            if (_masterActor != 0) {
                if ((bool)_mPopulateRtCfgHelper.Invoke(null, new[] { _sim }))
                    Console.WriteLine("[server] RuntimeConfig populated");
                if ((bool)_mSetMasterHelper.Invoke(null, new object[] { _sim, _masterActor })) {
                    Console.WriteLine($"[server] master client is now actor {_masterActor}");
                }
                _mEnsureAuthHelper.Invoke(null, new[] { _sim });
            }
        }

        void OnServerStart() {
            Console.WriteLine("[server] first tick");
            if ((bool)_mPopulateRtCfgHelper.Invoke(null, new[] { _sim }))
                Console.WriteLine("[server] RuntimeConfig populated");
            _mEnsureAuthHelper.Invoke(null, new[] { _sim });
        }

        // PlayerSimulationData structs (id >= 1024) carry Player/Object/Actor
        // in words 34/35/36. The headless plugin sim allocates them with
        // Actor = 0; clients resolve GetPlayerUserId through Actor, so an
        // owner check against the host's user id never matches and the
        // guest leaves after its owner-absence grace period. Actor numbers
        // are the player index (PlayerRef raw - 1) in this emulator.
        // The cloud plugin despawns a leaving player's objects and
        // notifies the remaining players; the headless server only
        // deleted the PlayerSimulationData struct on disconnect, so
        // the guest avatar meta (state authority = leaving player)
        // stayed in the lookup, kept being forwarded to the host
        // (body left standing in the store) and collided with the
        // same player rejoining under a new actor/PlayerRef
        // ("Conectando..." forever). Destroy every real-header meta
        // owned by the leaving player plus its player struct through
        // DestroyStateObject, which queues the destroy for every
        // remaining connection. Data-only scene relay metas
        // (WordCount 8191, no real header) are skipped: the remaining
        // clients own the real scene objects locally and a destroy
        // for that id would despawn them.
        void CleanupLeftPlayer(int playerRaw) {
            try {
                if (_sim == null || playerRaw <= 1) return;
                if (_fMetaLookup?.GetValue(_sim) is not System.Collections.IDictionary lookup) return;
                var destroy = _simType.GetMethod("DestroyStateObject", AnyFlags);
                if (destroy == null) return;
                var ids = new System.Collections.Generic.List<(int id, bool isStruct)>();
                int playerObjectId = 0;
                foreach (object meta in lookup.Values) {
                    var mt0 = meta.GetType();
                    if (_pMetaIsStruct.GetValue(meta) is not bool bs || !bs) continue;
                    if (Convert.ToInt32(mt0.GetField("WordCount", AnyFlags)?.GetValue(meta) ?? 0) != 37) continue;
                    object idObj0 = _pMetaId.GetValue(meta);
                    if (Convert.ToInt32(idObj0.GetType().GetField("Raw", AnyFlags)?.GetValue(idObj0) ?? 0) < 1024) continue;
                    object rpObj0 = mt0.GetMethod("get_RawPtr", AnyFlags)?.Invoke(meta, null);
                    if (rpObj0 == null) continue;
                    IntPtr rp0; unsafe { rp0 = new IntPtr(System.Reflection.Pointer.Unbox(rpObj0)); }
                    if (Marshal.ReadInt32(rp0, 34 * 4) == playerRaw)
                        playerObjectId = Marshal.ReadInt32(rp0, 35 * 4);
                }
                foreach (object meta in lookup.Values) {
                    var mt = meta.GetType();
                    object idObj = _pMetaId.GetValue(meta);
                    int idRaw = Convert.ToInt32(idObj.GetType().GetField("Raw", AnyFlags)?.GetValue(idObj) ?? 0);
                    int wc = Convert.ToInt32(mt.GetField("WordCount", AnyFlags)?.GetValue(meta) ?? 0);
                    bool isStruct = _pMetaIsStruct.GetValue(meta) is bool b && b;
                    if (isStruct) {
                        if (wc != 37 || idRaw < 1024) continue;
                        object rpObj = mt.GetMethod("get_RawPtr", AnyFlags)?.Invoke(meta, null);
                        if (rpObj == null) continue;
                        IntPtr rp; unsafe { rp = new IntPtr(System.Reflection.Pointer.Unbox(rpObj)); }
                        if (Marshal.ReadInt32(rp, 34 * 4) == playerRaw) ids.Add((idRaw, true));
                        continue;
                    }
                    if (wc == 8191 && idRaw != playerObjectId) continue;
                    object saObj = _pMetaStateAuth.GetValue(meta);
                    int saRaw = Convert.ToInt32(saObj.GetType().GetField("Raw", AnyFlags)?.GetValue(saObj) ?? 0);
                    if (saRaw == playerRaw) ids.Add((idRaw, false));
                }
                // Avatar/owned objects first, player struct last, so
                // remaining clients despawn the body before the
                // PlayerLeft callback fires from the struct destroy.
                ids.Sort((a, b2) => a.isStruct.CompareTo(b2.isStruct));
                foreach (var (idRaw, _) in ids) {
                    object nid = Activator.CreateInstance(_netIdType, (uint)idRaw);
                    destroy.Invoke(_sim, new[] { nid });
                }
                if (ids.Count > 0)
                    Console.WriteLine($"[server] player {playerRaw} cleanup: destroyed {ids.Count} meta(s) [{string.Join(",", ids.ConvertAll(x => x.id))}]");
                // DestroyStateObject in server mode leaves the
                // player-data lookup entry behind; drop it so a
                // rejoining player gets a fresh struct.
                try {
                    var fLookup = _simType.GetField("_playerDataLookup", AnyFlags);
                    if (fLookup?.GetValue(_sim) is System.Collections.IDictionary pdLookup) {
                        object pRef = _mPlayerFromRaw.Invoke(null, new object[] { playerRaw });
                        if (pdLookup.Contains(pRef)) pdLookup.Remove(pRef);
                    }
                } catch { }
            } catch (Exception ex) {
                Console.WriteLine($"[server] CleanupLeftPlayer({playerRaw}) failed: {ex.InnerException?.Message ?? ex.Message}");
            }
        }

        void FixPlayerStructActors() {
            try {
                if (_fMetaLookup?.GetValue(_sim) is not System.Collections.IDictionary lookup) return;
                foreach (object meta in lookup.Values) {
                    var mt = meta.GetType();
                    if (_pMetaIsStruct.GetValue(meta) is not bool isStruct || !isStruct) continue;
                    int wc = Convert.ToInt32(mt.GetField("WordCount", AnyFlags)?.GetValue(meta) ?? 0);
                    if (wc != 37) continue;
                    object idObj = _pMetaId.GetValue(meta);
                    int idRaw = Convert.ToInt32(idObj.GetType().GetField("Raw", AnyFlags)?.GetValue(idObj) ?? 0);
                    if (idRaw < 1024) continue;
                    object rpObj = mt.GetMethod("get_RawPtr", AnyFlags)?.Invoke(meta, null);
                    if (rpObj == null) continue;
                    IntPtr rp; unsafe { rp = new IntPtr(System.Reflection.Pointer.Unbox(rpObj)); }
                    int playerRaw = Marshal.ReadInt32(rp, 34 * 4);
                    if (playerRaw <= 1) continue;
                    int actor = playerRaw - 1;
                    if (Marshal.ReadInt32(rp, 36 * 4) != actor) {
                        Marshal.WriteInt32(rp, 36 * 4, actor);
                        Console.WriteLine($"[server] player struct {idRaw}: Actor set to {actor} (player {playerRaw})");
                        MarkAllWordsChangedPlain(_sim, meta);
                    }
                }
            } catch (Exception ex) {
                Console.WriteLine($"[server] FixPlayerStructActors failed: {ex.InnerException?.Message ?? ex.Message}");
            }
        }

        // A player object spawned before its owner's connection settled
        // may never send its header (change tick older than the acked
        // base tick), leaving a data-only relay meta other players
        // cannot create. Player objects share one prefab type, so clone
        // the header of a captured player object, adjusting id and
        // state authority; the relay meta already carries live data.
        void SynthesizePlayerObjectHeaders() {
            try {
                if (_fMetaLookup?.GetValue(_sim) is not System.Collections.IDictionary lookup) return;
                var byId = new System.Collections.Generic.Dictionary<int, object>();
                foreach (object meta in lookup.Values) {
                    object idObj = _pMetaId.GetValue(meta);
                    int idRaw = Convert.ToInt32(idObj.GetType().GetField("Raw", AnyFlags)?.GetValue(idObj) ?? 0);
                    byId[idRaw] = meta;
                }
                var playerObjects = new System.Collections.Generic.List<(int playerRaw, int objectId)>();
                foreach (object meta in lookup.Values) {
                    var mt = meta.GetType();
                    if (_pMetaIsStruct.GetValue(meta) is not bool isStruct || !isStruct) continue;
                    if (Convert.ToInt32(mt.GetField("WordCount", AnyFlags)?.GetValue(meta) ?? 0) != 37) continue;
                    object idObj = _pMetaId.GetValue(meta);
                    if (Convert.ToInt32(idObj.GetType().GetField("Raw", AnyFlags)?.GetValue(idObj) ?? 0) < 1024) continue;
                    object rpObj = mt.GetMethod("get_RawPtr", AnyFlags)?.Invoke(meta, null);
                    if (rpObj == null) continue;
                    IntPtr rp; unsafe { rp = new IntPtr(System.Reflection.Pointer.Unbox(rpObj)); }
                    int playerRaw = Marshal.ReadInt32(rp, 34 * 4);
                    int objectId = Marshal.ReadInt32(rp, 35 * 4);
                    if (playerRaw > 1 && objectId != 0) playerObjects.Add((playerRaw, objectId));
                }
                object template = null; IntPtr templatePtr = IntPtr.Zero; int templateWc = 0;
                foreach (var (_, objectId) in playerObjects) {
                    if (!byId.TryGetValue(objectId, out object meta)) continue;
                    var mt = meta.GetType();
                    int wc = Convert.ToInt32(mt.GetField("WordCount", AnyFlags)?.GetValue(meta) ?? 0);
                    if (wc <= 20 || wc == 8191) continue;
                    object rpObj = mt.GetMethod("get_RawPtr", AnyFlags)?.Invoke(meta, null);
                    if (rpObj == null) continue;
                    IntPtr rp; unsafe { rp = new IntPtr(System.Reflection.Pointer.Unbox(rpObj)); }
                    if ((Marshal.ReadInt32(rp, 6 * 4) & 4) == 0) continue; // SpawnedByClient
                    template = meta; templatePtr = rp; templateWc = wc;
                    break;
                }
                if (template == null) return;
                foreach (var (playerRaw, objectId) in playerObjects) {
                    if (!byId.TryGetValue(objectId, out object meta)) {
                        // No relay meta either: the owner never sent any
                        // data for its player object. Allocate one from
                        // the template header/data so other players can
                        // create the avatar; live updates from the owner
                        // will overwrite the copied data.
                        try {
                            var hdrType = _rt.GetType("Fusion.NetworkObjectHeader");
                            object hdr = Activator.CreateInstance(hdrType);
                            var handle = System.Runtime.InteropServices.GCHandle.Alloc(hdr, System.Runtime.InteropServices.GCHandleType.Pinned);
                            try {
                                IntPtr hp = handle.AddrOfPinnedObject();
                                for (int i = 0; i < 20; i++)
                                    Marshal.WriteInt32(hp, i * 4, Marshal.ReadInt32(templatePtr, i * 4));
                                Marshal.WriteInt32(hp, 0, objectId);
                                Marshal.WriteInt32(hp, 8 * 4, playerRaw);
                                hdr = Marshal.PtrToStructure(hp, hdrType);
                            } finally { handle.Free(); }
                            var alloc = _simType.GetMethods(AnyFlags).First(m =>
                                m.Name == "AllocateObject" && m.GetParameters().Length == 1);
                            object[] allocArgs = { hdr };
                            object newMeta = alloc.Invoke(_sim, allocArgs);
                            if (newMeta != null) {
                                object rpObj2 = newMeta.GetType().GetMethod("get_RawPtr", AnyFlags)?.Invoke(newMeta, null);
                                if (rpObj2 != null) {
                                    IntPtr rp2; unsafe { rp2 = new IntPtr(System.Reflection.Pointer.Unbox(rpObj2)); }
                                    for (int i = 20; i < templateWc; i++)
                                        Marshal.WriteInt32(rp2, i * 4, Marshal.ReadInt32(templatePtr, i * 4));
                                    // Offset the copied TRSP position so the
                                    // avatar does not overlap the template
                                    // player's avatar exactly.
                                    if (templateWc > 22) {
                                        float px = BitConverter.Int32BitsToSingle(Marshal.ReadInt32(rp2, 22 * 4));
                                        Marshal.WriteInt32(rp2, 22 * 4, BitConverter.SingleToInt32Bits(px + 1.0f));
                                    }
                                }
                                Console.WriteLine($"[server] player object {objectId}: meta allocated from template (words={templateWc}, player {playerRaw})");
                                MarkAllWordsChangedPlain(_sim, newMeta);
                            }
                        } catch (Exception ex) {
                            Console.WriteLine($"[server] allocate player object {objectId} failed: {ex.InnerException?.Message ?? ex.Message}");
                        }
                        continue;
                    }
                    if (meta == template) continue;
                    var mt = meta.GetType();
                    int wc = Convert.ToInt32(mt.GetField("WordCount", AnyFlags)?.GetValue(meta) ?? 0);
                    if (wc != 8191) continue;
                    object rpObj = mt.GetMethod("get_RawPtr", AnyFlags)?.Invoke(meta, null);
                    if (rpObj == null) continue;
                    IntPtr rp; unsafe { rp = new IntPtr(System.Reflection.Pointer.Unbox(rpObj)); }
                    for (int i = 0; i < 20; i++)
                        Marshal.WriteInt32(rp, i * 4, Marshal.ReadInt32(templatePtr, i * 4));
                    Marshal.WriteInt32(rp, 0, objectId);
                    Marshal.WriteInt32(rp, 8 * 4, playerRaw);
                    var wcField = mt.GetField("WordCount", AnyFlags);
                    wcField?.SetValue(meta, Convert.ChangeType(templateWc, wcField.FieldType));
                    object bc = template.GetType().GetField("BehaviourCount", AnyFlags)?.GetValue(template);
                    if (bc != null) mt.GetField("BehaviourCount", AnyFlags)?.SetValue(meta, bc);
                    Console.WriteLine($"[server] player object {objectId}: header synthesized from template (words={templateWc}, player {playerRaw})");
                    MarkAllWordsChangedPlain(_sim, meta);
                }
            } catch (Exception ex) {
                Console.WriteLine($"[server] SynthesizePlayerObjectHeaders failed: {ex.InnerException?.Message ?? ex.Message}");
            }
        }

        void MarkAllWordsChangedPlain(object sim, object meta, int skipWords = 0) {
            try {
                var mt = meta.GetType();
                int wordCount = Convert.ToInt32(mt.GetField("WordCount", AnyFlags).GetValue(meta));
                object tick = _simType.GetProperty("Tick", AnyFlags)?.GetValue(sim)
                    ?? _simType.GetMethod("get_Tick", AnyFlags).Invoke(sim, null);
                int tickRaw = Convert.ToInt32(tick.GetType().GetField("Raw", AnyFlags).GetValue(tick));
                int raw = tickRaw * 2;
                if (raw == 0) raw = 2;
                object ptrObj = mt.GetMethod("get_ChangesRaw", AnyFlags).Invoke(meta, null);
                IntPtr ptr;
                unsafe { ptr = new IntPtr(System.Reflection.Pointer.Unbox(ptrObj)); }
                // Only mark nonzero data words: scene relay metas are
                // 16384 words of mostly zeros, and marking all of them
                // floods the join snapshot past packet limits.
                IntPtr dataPtr = IntPtr.Zero;
                try {
                    object dpObj = mt.GetMethod("get_RawPtr", AnyFlags)?.Invoke(meta, null);
                    if (dpObj != null) unsafe { dataPtr = new IntPtr(System.Reflection.Pointer.Unbox(dpObj)); }
                } catch { }
                for (int i = skipWords; i < wordCount; i++) {
                    // Relay metas without a real header yet (8191 words)
                    // must not forward a fake header: the guest cannot
                    // allocate it and drops the whole packet.
                    if (i < 20 && wordCount == 8191) continue;
                    if (i >= 20 && dataPtr != IntPtr.Zero &&
                        System.Runtime.InteropServices.Marshal.ReadInt32(dataPtr, i * 4) == 0)
                        continue;
                    System.Runtime.InteropServices.Marshal.WriteInt32(ptr, i * 4, raw);
                }
                var ctType = _rt.GetType("Fusion.ChangeTick");
                object ct = ctType.GetMethod("FromRaw", AnyFlags).Invoke(null, new object[] { (uint)raw });
                mt.GetField("ChangedTick", AnyFlags)?.SetValue(meta, ct);
            } catch (Exception ex) {
                Console.WriteLine($"[server] MarkAllWordsChanged failed: {ex.InnerException?.Message ?? ex.Message}");
            }
        }

        void OnPlayerJoined(int playerRaw) {
            Console.WriteLine($"[server] Player({playerRaw}) joined");
            _joinMarkStart = _clock.Elapsed.TotalSeconds + 1;
            _joinMarkUntil = _clock.Elapsed.TotalSeconds + 180;
            // Keep ack lag high through scene load / object spawn after
            // a join (host picks a store, guest loads it), then drop it.
            double ackWindow = _players.Count <= 1 ? 120 : 75;
            _ackLagUntil = Math.Max(_ackLagUntil, _clock.Elapsed.TotalSeconds + ackWindow);
            if (_players.Count > 1)
                _ackRewindUntil = 0; // rewind experiment: did not resend headers

            if (_sim == null || _mTryGetConnForPlayer == null || _fMetaLookup == null) return;
            object pRef = _mPlayerFromRaw.Invoke(null, new object[] { playerRaw });
            object[] callArgs = { pRef, null };
            if (!(bool)_mTryGetConnForPlayer.Invoke(_sim, callArgs) || callArgs[1] == null) return;
            object conn = callArgs[1];
            var lookup = _fMetaLookup.GetValue(_sim) as System.Collections.IDictionary;
            if (lookup == null) return;
            foreach (object meta in lookup.Values) {
                // Include internal struct objects (RuntimeConfig, SceneInfo,
                // PhysicsInfo): without RuntimeConfig replicated to the
                // client, Simulation.Update never ticks or sends packets.
                object nid = _pMetaId.GetValue(meta);
                object od = _mGetObjData.Invoke(conn, new object[] { nid, true, false });
                _mAddInterested?.Invoke(conn, new[] { meta });
                if (nid.ToString().Contains("RuntimeConfig")) {
                    _rtCfgMeta = meta;
                    MarkAllWordsChangedPlain(_sim, meta);
                }
            }
        }

        int _objChangedLogCount;
        void OnObjectChanged(object sim, uint idRaw, int playerRaw, int changeType) {
            if (_sim == null || changeType != 0) return; // Create == 0
            object nid = Activator.CreateInstance(_netIdType, idRaw);
            object creator = _mPlayerFromRaw.Invoke(null, new object[] { playerRaw });
            var conns = _pSimConns.GetValue(_sim) as System.Collections.IEnumerable;
            if (conns == null) return;
            foreach (object conn in conns) {
                object cPlayer = _mConn2Player.Invoke(_sim, new[] { conn });
                if (!Equals(cPlayer, creator)) {
                    _mGetObjData.Invoke(conn, new object[] { nid, true, false });
                }
            }
        }

        void OnMessageInternal(object sim, int sourcePlayerRaw, int internalType, byte[] payload) {
            if (_sim == null || payload == null) return;
            object source = _mPlayerFromRaw.Invoke(null, new object[] { sourcePlayerRaw });
            switch (internalType) {
                case 3 when payload.Length >= 12: { // SharedModeSetAlwaysInterested
                    uint objRaw = BitConverter.ToUInt32(payload, 0);
                    int interested = BitConverter.ToInt32(payload, 4);
                    int targetEnc = BitConverter.ToInt32(payload, 8);
                    object target = _mPlayerFromEncoded.Invoke(null, new object[] { targetEnc });
                    object[] metaArgs = { Activator.CreateInstance(_netIdType, objRaw), null };
                    if (!(bool)_mTryGetMeta.Invoke(_sim, metaArgs) || metaArgs[1] == null) return;
                    object[] connArgs = { target, null };
                    if (!(bool)_mTryGetConnForPlayer.Invoke(_sim, connArgs) || connArgs[1] == null) return;
                    if (interested != 0) _mAddInterested?.Invoke(connArgs[1], new[] { metaArgs[1] });
                    else _mRemInterested?.Invoke(connArgs[1], new[] { metaArgs[1] });
                    break;
                }
                case 4 when payload.Length >= 8: { // SharedModeRequestStateAuthority
                    uint objRaw = BitConverter.ToUInt32(payload, 0);
                    bool acquire = BitConverter.ToInt32(payload, 4) != 0;
                    object[] metaArgs = { Activator.CreateInstance(_netIdType, objRaw), null };
                    if (!(bool)_mTryGetMeta.Invoke(_sim, metaArgs) || metaArgs[1] == null) return;
                    object meta = metaArgs[1];
                    object cur = _pMetaStateAuth.GetValue(meta);
                    if (acquire) {
                        if (Equals(cur, source)) return;
                        bool isNone = (bool)_pPlayerIsNone.GetValue(cur);
                        bool valid = (bool)_mPlayerValid.Invoke(_sim, new[] { cur });
                        object hdr = _pMetaHeader.GetValue(meta);
                        int flags = Convert.ToInt32(_fHeaderFlags.GetValue(hdr));
                        bool overridable = (flags & 16) != 0; // AllowStateAuthorityOverride == 16
                        if (isNone || !valid || overridable) _pMetaStateAuth.SetValue(meta, source);
                    } else if (Equals(cur, source)) {
                        _pMetaStateAuth.SetValue(meta, _playerRefType.GetProperty("None", BindingFlags.Public | BindingFlags.Static).GetValue(null));
                    }
                    break;
                }
                case 6 when payload.Length >= 4: { // SetPlayerObject
                    uint objRaw = BitConverter.ToUInt32(payload, 0);
                    _mSetPlayerObj?.Invoke(_sim, new[] { source, Activator.CreateInstance(_netIdType, objRaw) });
                    break;
                }
            }
        }
    }
}
