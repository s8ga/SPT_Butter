using System;
using System.Numerics;
using System.Reflection;
using System.Runtime.InteropServices;
using System.Threading;
using EFT.Utilities;
using SPT_Butter.Core;
using SPTushonka.Reflection.Patching;
using Unity.Jobs.LowLevel.Unsafe;

namespace SPT_Butter.Modules;

/// <summary>
/// Pins the EFT client process and Unity main thread to highest-efficiency-class cores on hybrid topologies,
/// preventing <c>CpuAffinityHelper.SetAffinityToLogicalCoresEnabled</c> from resetting the affinity mask.
/// </summary>
internal static class CpuAffinityOpt
{
    public static IPerfOptModule Module { get; } = new ModuleAdapter();
    private static bool _isHealthy;
    private static string _healthDetail = "uninitialized";
    private const int RelationProcessorCore = 0;
    private const int RelationCache = 2;
    private const int ErrorInsufficientBuffer = 122;
    private const uint ThreadSetInformation = 0x0020;
    private const uint ThreadQueryInformation = 0x0040;

    [StructLayout(LayoutKind.Sequential)]
    private struct GroupAffinity
    {
        public UIntPtr Mask;
        public ushort Group;
        public ushort Reserved0;
        public ushort Reserved1;
        public ushort Reserved2;
    }

    [DllImport("kernel32.dll", SetLastError = true)]
    private static extern IntPtr GetCurrentProcess();

    [DllImport("kernel32.dll")]
    private static extern uint GetCurrentThreadId();

    [DllImport("kernel32.dll", SetLastError = true)]
    private static extern IntPtr OpenThread(uint dwDesiredAccess, bool bInheritHandle, uint dwThreadId);

    [DllImport("kernel32.dll", SetLastError = true)]
    private static extern bool CloseHandle(IntPtr hObject);

    [DllImport("kernel32.dll", SetLastError = true)]
    private static extern bool GetProcessAffinityMask(IntPtr hProcess, out UIntPtr lpProcessAffinityMask, out UIntPtr lpSystemAffinityMask);

    [DllImport("kernel32.dll", SetLastError = true)]
    private static extern bool SetProcessAffinityMask(IntPtr hProcess, UIntPtr dwProcessAffinityMask);

    [DllImport("kernel32.dll", SetLastError = true)]
    private static extern UIntPtr SetThreadAffinityMask(IntPtr hThread, UIntPtr dwThreadAffinityMask);

    [DllImport("kernel32.dll", SetLastError = true)]
    private static extern bool GetLogicalProcessorInformationEx(int RelationshipType, IntPtr Buffer, ref uint ReturnedLength);

    private static readonly object Sync = new();
    private static bool _initialized;
    private static bool _enabled;
    private static int _policy; // 0=auto(all_cores/vcache_ccd), 1=pcores_only, 2=pcores_plus_4e, 3=all_unpinned, 4=single_ccd
    private static bool _isHybrid;
    private static UIntPtr _originalProcessMask;
    private static UIntPtr _systemMask;
    private static UIntPtr _pCoreMask;
    private static UIntPtr _pCorePlus4EMask;
    private static uint _mainThreadId;
    private static IntPtr _mainThreadHandle;
    private static int _blockedRelockCalls;
    private static int _configuredJobWorkerCount;
    private static bool _hadCustomWorkerCount;
    private static bool _autoClampedWorkers;
    private static uint _maxL3SliceMB;
    private static uint _minL3SliceMB;
    private static uint _totalL3MB;
    private static int _l3SliceCount;
    private static UIntPtr _bestL3SliceMask;
    private static int _bestL3SliceThreads;
    private static int _effectiveLogicalCores;
    private static AffinitySetPatch _patch;

    public static bool Enabled
    {
        get => _enabled;
        set
        {
            EnsureInitialized();
            if (_enabled == value) return;
            _enabled = value;
            ApplyCurrentPolicy();
        }
    }

    public static int Policy
    {
        get => _policy;
        set
        {
            EnsureInitialized();
            int clamped = value < 0 ? 0 : (value > 4 ? 4 : value);
            if (_policy == clamped) return;
            _policy = clamped;
            ApplyCurrentPolicy();
        }
    }

    public static int JobWorkerCount
    {
        get => _configuredJobWorkerCount;
        set
        {
            _autoClampedWorkers = false;
            ApplyJobWorkerCount(value);
        }
    }

    private static void ApplyJobWorkerCount(int value, bool isAutoClamp = false)
    {
        if (value <= 0)
        {
            if (!isAutoClamp) _configuredJobWorkerCount = 0;
            if (_hadCustomWorkerCount || _autoClampedWorkers)
            {
                try { JobsUtility.ResetJobWorkerCount(); } catch { }
                _hadCustomWorkerCount = false;
                _autoClampedWorkers = false;
            }
            return;
        }
        try
        {
            int maxWorkers = Math.Max(4, JobsUtility.JobWorkerMaximumCount);
            int clamped = Math.Clamp(value, 4, maxWorkers);
            JobsUtility.JobWorkerCount = clamped;
            if (isAutoClamp)
            {
                _autoClampedWorkers = true;
            }
            else
            {
                _configuredJobWorkerCount = clamped;
                _hadCustomWorkerCount = true;
                _autoClampedWorkers = false;
            }
        }
        catch { }
    }

    public static string PolicyName => _policy switch
    {
        1 => "pcores_only",
        2 => "pcores_plus_4e",
        3 => "all_unpinned",
        4 => "single_ccd",
        _ => IsDualCcdAsymmetric3DVcache ? "auto_vcache_ccd" : (IsDualCcdSymmetric ? "auto_ccd0_main" : "all_cores")
    };

    public static bool IsHybrid => _isHybrid;
    public static ulong OriginalMask => _originalProcessMask.ToUInt64();
    public static ulong SystemMask => _systemMask.ToUInt64();
    public static ulong PCoreMask => _pCoreMask.ToUInt64();
    public static ulong PCorePlus4EMask => _pCorePlus4EMask.ToUInt64();
    public static ulong ECoreMask => _isHybrid ? (_systemMask.ToUInt64() & ~_pCoreMask.ToUInt64()) : 0UL;
    public static uint MainThreadId => _mainThreadId;
    public static int BlockedRelockCalls => _blockedRelockCalls;
    public static uint MaxL3SliceMB { get { EnsureInitialized(); return _maxL3SliceMB; } }
    public static uint MinL3SliceMB { get { EnsureInitialized(); return _minL3SliceMB; } }
    public static uint TotalL3MB { get { EnsureInitialized(); return _totalL3MB; } }
    public static int L3SliceCount { get { EnsureInitialized(); return _l3SliceCount; } }
    public static ulong BestL3SliceMask { get { EnsureInitialized(); return _bestL3SliceMask.ToUInt64(); } }
    public static int BestL3SliceThreads { get { EnsureInitialized(); return _bestL3SliceThreads; } }
    public static bool IsLarge3DVcache => MaxL3SliceMB >= 64u;
    public static bool IsDualCcdAsymmetric3DVcache
    {
        get
        {
            EnsureInitialized();
            return !_isHybrid && _l3SliceCount >= 2 && _maxL3SliceMB >= 64u && _maxL3SliceMB > _minL3SliceMB && _bestL3SliceThreads >= 12 && _bestL3SliceMask != UIntPtr.Zero;
        }
    }
    public static bool IsDualCcdSymmetric
    {
        get
        {
            EnsureInitialized();
            return !_isHybrid && _l3SliceCount == 2 && _maxL3SliceMB >= 32u && _maxL3SliceMB == _minL3SliceMB && _bestL3SliceThreads >= 12 && _bestL3SliceMask != UIntPtr.Zero;
        }
    }
    public static string TopologySummary
    {
        get
        {
            EnsureInitialized();
            if (_isHybrid) return $"Hybrid(P=0x{_pCoreMask.ToUInt64():X},Sys=0x{_systemMask.ToUInt64():X})";
            if (IsDualCcdAsymmetric3DVcache) return $"DualCCD-3DVcache({_maxL3SliceMB}+{_minL3SliceMB}MB,CCD=0x{_bestL3SliceMask.ToUInt64():X})";
            if (IsDualCcdSymmetric) return $"DualCCD-Sym({_l3SliceCount}x{_maxL3SliceMB}MB,CCD0=0x{_bestL3SliceMask.ToUInt64():X})";
            return $"Uniform(L3={_maxL3SliceMB}MB,Slices={_l3SliceCount})";
        }
    }
    public static int EffectiveLogicalCoreCount
    {
        get
        {
            EnsureInitialized();
            ulong mask = ReadCurrentProcessMask();
            if (mask != 0UL) return BitOperations.PopCount(mask);
            return _effectiveLogicalCores > 0 ? _effectiveLogicalCores : Environment.ProcessorCount;
        }
    }

    public static ulong ReadCurrentProcessMask()
    {
        return GetProcessAffinityMask(GetCurrentProcess(), out UIntPtr proc, out _) ? proc.ToUInt64() : 0;
    }

    public static void Initialize(bool initialEnabled)
    {
        EnsureInitialized();
        _isHealthy = PatchHelper.TryEnable(ref _patch, "cpu_affinity", out string err);
        _healthDetail = _isHealthy ? "ok" : err;
        _enabled = initialEnabled;
        ApplyCurrentPolicy();
    }

    internal static void ReapplyPolicy()
    {
        if (_initialized && _enabled)
        {
            ApplyCurrentPolicy();
        }
    }

    public static void CaptureMainThreadOnUpdate()
    {
        if (_mainThreadHandle != IntPtr.Zero) return;
        lock (Sync)
        {
            if (_mainThreadHandle != IntPtr.Zero) return;
            uint tid = GetCurrentThreadId();
            IntPtr h = OpenThread(ThreadSetInformation | ThreadQueryInformation, false, tid);
            if (h != IntPtr.Zero)
            {
                _mainThreadId = tid;
                _mainThreadHandle = h;
                if (_enabled)
                {
                    ApplyMainThreadMaskLocked();
                }
            }
        }
    }

    public static void Shutdown()
    {
        lock (Sync)
        {
            _enabled = false;
            ApplyJobWorkerCount(0);
            ApplyRestoreLocked();
            if (_mainThreadHandle != IntPtr.Zero)
            {
                CloseHandle(_mainThreadHandle);
                _mainThreadHandle = IntPtr.Zero;
            }
            PatchHelper.SafeDisable(ref _patch);
        }
    }

    private sealed class ModuleAdapter : IPerfOptModule
    {
        public string Id => "cpu_affinity";
        public bool Enabled { get => CpuAffinityOpt.Enabled; set => CpuAffinityOpt.Enabled = value; }
        public bool IsHealthy => _isHealthy;
        public string HealthDetail => _healthDetail;
        public void OnRaidUpdate(int frame) { }
        public void OnRaidExit() { }
        public void Shutdown() => CpuAffinityOpt.Shutdown();

        public void RegisterMutators(PerfOptMutatorTable mutators)
        {
            mutators.BindBool("perfopt:CpuAffinity.Enabled", () => Enabled, v => Enabled = v);
            mutators.BindInt("perfopt:CpuAffinity.Policy", () => Policy, v => Policy = v);
            mutators.BindInt("perfopt:CpuAffinity.JobWorkerCount", () => JobWorkerCount, v => JobWorkerCount = v);
        }

        public object CaptureSnapshot()
        {
            int activeWorkers = 0;
            try { activeWorkers = JobsUtility.JobWorkerCount; } catch { }
            return new
            {
                enabled = Enabled,
                healthy = _isHealthy,
                policy = Policy,
                policy_name = PolicyName,
                job_worker_count_cfg = JobWorkerCount,
                active_job_workers = activeWorkers,
                effective_logical_cores = EffectiveLogicalCoreCount,
                max_l3_slice_mb = MaxL3SliceMB,
                min_l3_slice_mb = MinL3SliceMB,
                total_l3_mb = TotalL3MB,
                l3_slice_count = L3SliceCount,
                best_l3_slice_mask = $"0x{BestL3SliceMask:X}",
                is_3d_vcache = IsLarge3DVcache,
                is_dual_ccd_vcache = IsDualCcdAsymmetric3DVcache,
                is_dual_ccd_sym = IsDualCcdSymmetric,
                topology_summary = TopologySummary,
                is_hybrid = IsHybrid,
                original_mask = $"0x{OriginalMask:X}",
                system_mask = $"0x{SystemMask:X}",
                pcore_mask = $"0x{PCoreMask:X}",
                pcore_plus_4e_mask = $"0x{PCorePlus4EMask:X}",
                current_process_mask = $"0x{ReadCurrentProcessMask():X}",
                main_thread_id = MainThreadId,
                blocked_relock_calls = BlockedRelockCalls
            };
        }
    }

    /// <summary>Lazily computes the P-core affinity mask once per process lifetime.</summary>
    private static void EnsureInitialized()
    {
        if (_initialized) return;
        lock (Sync)
        {
            if (_initialized) return;
            _initialized = true;

            if (GetProcessAffinityMask(GetCurrentProcess(), out UIntPtr procMask, out UIntPtr sysMask))
            {
                _originalProcessMask = procMask;
                _systemMask = sysMask;
            }

            _pCoreMask = DiscoverPCoreMask(out _isHybrid);
            if (_pCoreMask == UIntPtr.Zero)
            {
                _pCoreMask = _originalProcessMask != UIntPtr.Zero ? _originalProcessMask : _systemMask;
            }
            _pCorePlus4EMask = ComputePCorePlus4EMask(_systemMask, _pCoreMask);
            ulong effMask = _originalProcessMask != UIntPtr.Zero ? _originalProcessMask.ToUInt64() : _systemMask.ToUInt64();
            _effectiveLogicalCores = effMask != 0UL ? BitOperations.PopCount(effMask) : Environment.ProcessorCount;
            DiscoverL3CacheTopology(out _maxL3SliceMB, out _minL3SliceMB, out _totalL3MB, out _l3SliceCount, out _bestL3SliceMask, out _bestL3SliceThreads);
        }
    }

    private static UIntPtr ComputePCorePlus4EMask(UIntPtr sysMask, UIntPtr pCoreMask)
    {
        ulong sys = sysMask.ToUInt64();
        ulong pCore = pCoreMask.ToUInt64();
        ulong eRemaining = sys & ~pCore;
        ulong pickedE = 0;
        int count = 0;
        for (int bit = 0; bit < 64 && count < 4; bit++)
        {
            ulong m = 1UL << bit;
            if ((eRemaining & m) != 0)
            {
                pickedE |= m;
                count++;
            }
        }
        return new UIntPtr(pCore | pickedE);
    }

    private static void ApplyCurrentPolicy()
    {
        lock (Sync)
        {
            if (_enabled)
            {
                bool dualVcache = !_isHybrid && _l3SliceCount >= 2 && _maxL3SliceMB >= 64u && _maxL3SliceMB > _minL3SliceMB && _bestL3SliceThreads >= 12 && _bestL3SliceMask != UIntPtr.Zero;
                bool dualSym = !_isHybrid && _l3SliceCount == 2 && _maxL3SliceMB >= 32u && _maxL3SliceMB == _minL3SliceMB && _bestL3SliceThreads >= 12 && _bestL3SliceMask != UIntPtr.Zero;
                bool externalNarrowed = _originalProcessMask != UIntPtr.Zero
                    && _systemMask != UIntPtr.Zero
                    && _originalProcessMask != _systemMask
                    && BitOperations.PopCount(_originalProcessMask.ToUInt64()) < BitOperations.PopCount(_systemMask.ToUInt64());

                bool pinProcessToSingleCcd = false;
                UIntPtr procMask;
                if (_policy == 1)
                {
                    procMask = _pCoreMask != UIntPtr.Zero ? _pCoreMask : _systemMask;
                }
                else if (_policy == 2)
                {
                    procMask = _pCorePlus4EMask != UIntPtr.Zero ? _pCorePlus4EMask : _systemMask;
                }
                else if (_policy == 3)
                {
                    procMask = _systemMask;
                }
                else if (_policy == 4 && (dualVcache || dualSym))
                {
                    procMask = _bestL3SliceMask;
                    pinProcessToSingleCcd = true;
                }
                else if (_policy == 0 && dualVcache && !PerfOptFrameDriver.IsHeadless && !externalNarrowed)
                {
                    // Asymmetric 3D V-Cache (7900X3D/7950X3D/9900X3D/9950X3D): keep process + JobWorkers inside the V-Cache CCD
                    // (rescues Linux Proton and Windows setups where Xbox Game Bar CCD parking is inactive).
                    procMask = _bestL3SliceMask;
                    pinProcessToSingleCcd = true;
                }
                else
                {
                    procMask = _systemMask;
                }

                if (procMask != UIntPtr.Zero && (procMask.ToUInt64() & _systemMask.ToUInt64()) != 0UL)
                {
                    SetProcessAffinityMask(GetCurrentProcess(), procMask);
                }

                if (pinProcessToSingleCcd)
                {
                    // Prevent 31+ Unity JobWorkers from spin-contending inside a single 12T/16T CCD.
                    if (_configuredJobWorkerCount <= 0)
                    {
                        try
                        {
                            int curWorkers = JobsUtility.JobWorkerCount;
                            int targetWorkers = Math.Clamp(_bestL3SliceThreads - 2, 4, Math.Max(4, curWorkers));
                            if (curWorkers > targetWorkers)
                            {
                                ApplyJobWorkerCount(targetWorkers, isAutoClamp: true);
                            }
                        }
                        catch { }
                    }
                }
                else if (_autoClampedWorkers && _configuredJobWorkerCount <= 0)
                {
                    ApplyJobWorkerCount(0, isAutoClamp: true);
                }

                ApplyMainThreadMaskLocked();
            }
            else
            {
                if (_autoClampedWorkers && _configuredJobWorkerCount <= 0)
                {
                    ApplyJobWorkerCount(0, isAutoClamp: true);
                }
                ApplyRestoreLocked();
            }
        }
    }

    private static void ApplyMainThreadMaskLocked()
    {
        if (_mainThreadHandle == IntPtr.Zero) return;
        if (_policy == 3)
        {
            if (_systemMask != UIntPtr.Zero)
            {
                SetThreadAffinityMask(_mainThreadHandle, _systemMask);
            }
            return;
        }
        if (_isHybrid && _pCoreMask != UIntPtr.Zero)
        {
            SetThreadAffinityMask(_mainThreadHandle, _pCoreMask);
            return;
        }
        bool dualCcd = !_isHybrid
            && _l3SliceCount >= 2
            && _maxL3SliceMB >= 32u
            && _bestL3SliceThreads >= 12
            && _bestL3SliceMask != UIntPtr.Zero
            && (_maxL3SliceMB > _minL3SliceMB || _l3SliceCount == 2);
        if (dualCcd && (_bestL3SliceMask.ToUInt64() & _systemMask.ToUInt64()) != 0UL)
        {
            // Pin Unity MainThread inside the V-Cache CCD (asymmetric X3D) or CCD0 (symmetric dual-CCD)
            // so the OS scheduler never bounces hot GameWorld/RendererScene state across Infinity Fabric.
            SetThreadAffinityMask(_mainThreadHandle, _bestL3SliceMask);
        }
    }

    private static void ApplyRestoreLocked()
    {
        if (_originalProcessMask != UIntPtr.Zero)
        {
            SetProcessAffinityMask(GetCurrentProcess(), _originalProcessMask);
        }
        if (_mainThreadHandle != IntPtr.Zero && _systemMask != UIntPtr.Zero)
        {
            SetThreadAffinityMask(_mainThreadHandle, _originalProcessMask != UIntPtr.Zero ? _originalProcessMask : _systemMask);
        }
    }

    /// <summary>
    /// Queries Windows <c>GetLogicalProcessorInformationEx</c> (<c>RelationProcessorCore</c>) to build
    /// a mask of highest-<c>EfficiencyClass</c> cores; sets <paramref name="isHybrid"/> when multiple classes exist.
    /// </summary>
    private static unsafe UIntPtr DiscoverPCoreMask(out bool isHybrid)
    {
        isHybrid = false;
        uint len = 0;
        GetLogicalProcessorInformationEx(RelationProcessorCore, IntPtr.Zero, ref len);
        if (len == 0 || Marshal.GetLastWin32Error() != ErrorInsufficientBuffer)
        {
            return UIntPtr.Zero;
        }

        IntPtr buffer = Marshal.AllocHGlobal((int)len);
        try
        {
            if (!GetLogicalProcessorInformationEx(RelationProcessorCore, buffer, ref len))
            {
                return UIntPtr.Zero;
            }

            byte minEff = byte.MaxValue;
            byte maxEff = byte.MinValue;
            ulong maxMask = 0;

            uint offset = 0;
            while (offset + 8 <= len)
            {
                byte* entry = (byte*)buffer + offset;
                int relationship = *(int*)entry;
                uint size = *(uint*)(entry + 4);
                if (size < 32 || offset + size > len) break;

                if (relationship == RelationProcessorCore)
                {
                    byte effClass = *(entry + 9);
                    ushort groupCount = *(ushort*)(entry + 30);
                    if (groupCount >= 1)
                    {
                        GroupAffinity* ga = (GroupAffinity*)(entry + 32);
                        if (ga->Group == 0)
                        {
                            if (effClass < minEff) minEff = effClass;
                            if (effClass > maxEff)
                            {
                                maxEff = effClass;
                                maxMask = ga->Mask.ToUInt64();
                            }
                            else if (effClass == maxEff)
                            {
                                maxMask |= ga->Mask.ToUInt64();
                            }
                        }
                    }
                }
                offset += size;
            }

            isHybrid = maxEff > minEff && maxMask != 0;
            return new UIntPtr(maxMask);
        }
        finally
        {
            Marshal.FreeHGlobal(buffer);
        }
    }

    /// <summary>
    /// Queries Windows <c>GetLogicalProcessorInformationEx</c> (<c>RelationCache</c>) to determine
    /// distinct Group-0 L3 cache slices, sizes (max/min/total MB), and the best L3 CCD affinity mask.
    /// </summary>
    private static unsafe void DiscoverL3CacheTopology(
        out uint maxL3SliceMb,
        out uint minL3SliceMb,
        out uint totalL3Mb,
        out int l3SliceCount,
        out UIntPtr bestL3SliceMask,
        out int bestL3SliceThreads)
    {
        maxL3SliceMb = 0;
        minL3SliceMb = 0;
        totalL3Mb = 0;
        l3SliceCount = 0;
        bestL3SliceMask = UIntPtr.Zero;
        bestL3SliceThreads = 0;
        uint len = 0;
        GetLogicalProcessorInformationEx(RelationCache, IntPtr.Zero, ref len);
        if (len == 0 || Marshal.GetLastWin32Error() != ErrorInsufficientBuffer)
        {
            return;
        }

        IntPtr buffer = Marshal.AllocHGlobal((int)len);
        try
        {
            if (!GetLogicalProcessorInformationEx(RelationCache, buffer, ref len))
            {
                return;
            }

            uint maxBytes = 0;
            uint minBytes = uint.MaxValue;
            ulong totalBytes = 0;
            ulong bestMask = 0;
            int sliceCount = 0;
            ulong seenUnion = 0;
            uint offset = 0;
            while (offset + 40 <= len)
            {
                byte* entry = (byte*)buffer + offset;
                int relationship = *(int*)entry;
                uint size = *(uint*)(entry + 4);
                if (size < 40 || offset + size > len) break;

                if (relationship == RelationCache)
                {
                    byte level = *(entry + 8);
                    uint cacheBytes = *(uint*)(entry + 12);
                    int cacheType = *(int*)(entry + 16);
                    if (level == 3 && (cacheType == 0 || cacheType == 2) && cacheBytes > 0)
                    {
                        ulong sliceMask = 0;
                        ushort group = 0;
                        if (size >= 56)
                        {
                            sliceMask = *(ulong*)(entry + 40);
                            group = *(ushort*)(entry + 48);
                        }

                        if (group == 0)
                        {
                            bool distinct = sliceMask == 0 || (seenUnion & sliceMask) == 0;
                            if (distinct)
                            {
                                seenUnion |= sliceMask;
                                sliceCount++;
                                totalBytes += cacheBytes;
                                if (cacheBytes < minBytes) minBytes = cacheBytes;
                                if (cacheBytes > maxBytes
                                    || (cacheBytes == maxBytes && sliceMask != 0 && (bestMask == 0 || sliceMask < bestMask)))
                                {
                                    maxBytes = cacheBytes;
                                    bestMask = sliceMask;
                                }
                            }
                        }
                    }
                }
                offset += size;
            }

            maxL3SliceMb = maxBytes / (1024u * 1024u);
            minL3SliceMb = minBytes == uint.MaxValue ? 0u : (minBytes / (1024u * 1024u));
            totalL3Mb = (uint)(totalBytes / (1024UL * 1024UL));
            l3SliceCount = sliceCount;
            bestL3SliceMask = new UIntPtr(bestMask);
            bestL3SliceThreads = bestMask != 0UL ? BitOperations.PopCount(bestMask) : 0;
        }
        finally
        {
            Marshal.FreeHGlobal(buffer);
        }
    }

    /// <summary>
    /// Blocks <c>CpuAffinityHelper.SetAffinityToLogicalCoresEnabled</c> from overwriting the configured affinity policy.
    /// </summary>
    private sealed class AffinitySetPatch : ModulePatch
    {
        protected override MethodBase GetTargetMethod()
            => typeof(CpuAffinityHelper).GetMethod(
                nameof(CpuAffinityHelper.SetAffinityToLogicalCoresEnabled),
                BindingFlags.Public | BindingFlags.Static);

        [PatchPrefix]
        private static bool Prefix(bool enabled)
        {
            if (!_enabled)
            {
                return true;
            }

            Interlocked.Increment(ref _blockedRelockCalls);
            ApplyCurrentPolicy();
            return false;
        }
    }
}
