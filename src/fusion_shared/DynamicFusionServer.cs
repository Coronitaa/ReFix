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

    public static void NotifyPlayerJoined(int playerRaw) => PlayerJoinedHandler?.Invoke(playerRaw);
    public static void NotifyPlayerLeft(int playerRaw) => PlayerLeftHandler?.Invoke(playerRaw);
    public static void NotifyServerStart() => ServerStartHandler?.Invoke();
    public static void NotifyObjectChanged(object sim, uint idRaw, int playerRaw, int changeType) =>
        ObjectChangedHandler?.Invoke(sim, idRaw, playerRaw, changeType);
    public static void OnMessageInternalCompat(object sim, int sourcePlayerRaw, int internalType, byte[] payload) =>
        InternalMessageHandler?.Invoke(sim, sourcePlayerRaw, internalType, payload);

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
            } else if (im.Name == "get_CanReceivePlayerJoinLeaveCallbacks" || im.Name == "OnRemoteDestroy" || im.Name == "OnStateAuthorityRequested") {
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
            il.Append(il.Create(OpCodes.Ret));
        }
        helperType.Methods.Add(ensureAuth);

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
                if (!session.Dispatch(msg)) return 0;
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
        readonly FieldInfo _fMetaLookup;
        readonly FieldInfo _fConnLastAck;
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

            _fMetaLookup = _simType.GetField("_metaLookup", AnyFlags);
            _fConnLastAck = _simConnType.GetField("_latestTickAcknowledged", AnyFlags);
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
                bool shouldBeReliable = reliable || IsConnectionUnacknowledged(actor);
                _bridge.SendData(actor, (byte*)buf, len, shouldBeReliable);
                return len;
            };
            FusionRuntimeHooks.PlayerJoinedHandler = OnPlayerJoined;
            FusionRuntimeHooks.PlayerLeftHandler = raw => Console.WriteLine($"[server] Player({raw}) left");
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
                case Bridge.Data when msg.Count > 6:
                    _incoming.Enqueue((Bridge.Int(msg, 1), msg.Slice(6).ToArray()));
                    break;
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
            return (int)_fConnLastAck.GetValue(callArgs[1]) == 0;
        }

        public void Update() {
            if (_sim == null) return;
            double now = _clock.Elapsed.TotalSeconds;
            double dt = now - _lastUpdate;
            if (dt <= 0) return;
            _lastUpdate = now;
            _mSimUpdate.Invoke(_sim, new object[] { dt });
            if (_masterActor != 0) {
                if ((bool)_mSetMasterHelper.Invoke(null, new object[] { _sim, _masterActor })) {
                    Console.WriteLine($"[server] master client is now actor {_masterActor}");
                }
                _mEnsureAuthHelper.Invoke(null, new[] { _sim });
            }
        }

        void OnServerStart() {
            Console.WriteLine("[server] first tick");
            _mEnsureAuthHelper.Invoke(null, new[] { _sim });
        }

        void OnPlayerJoined(int playerRaw) {
            Console.WriteLine($"[server] Player({playerRaw}) joined");
            if (_sim == null || _mTryGetConnForPlayer == null || _fMetaLookup == null) return;
            object pRef = _mPlayerFromRaw.Invoke(null, new object[] { playerRaw });
            object[] callArgs = { pRef, null };
            if (!(bool)_mTryGetConnForPlayer.Invoke(_sim, callArgs) || callArgs[1] == null) return;
            object conn = callArgs[1];
            var lookup = _fMetaLookup.GetValue(_sim) as System.Collections.IDictionary;
            if (lookup == null) return;
            foreach (object meta in lookup.Values) {
                if ((bool)_pMetaIsStruct.GetValue(meta)) continue;
                object nid = _pMetaId.GetValue(meta);
                _mGetObjData.Invoke(conn, new object[] { nid, true, false });
            }
        }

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
