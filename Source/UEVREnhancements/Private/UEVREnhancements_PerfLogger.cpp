/**
 * Written/Maintained by Claude AI (because I don't know the internals of UE and OpenXR like it does, and this is a hobby, not my day job).
 *
 * Frame time logger for VR performance testing. Idle unless started from the console:
 *
 *   VRPerf.Start <label> [seconds=60] [settle=10] [runs=1]
 *   VRPerf.Sweep <label> [features|tuning|shadows|floor|effects] [seconds=8] [settle=4]
 *   VRPerf.Stop
 *
 * Sweep changes some rendering settings at a time and records each step as <label>-<step>. "features" turns features off in
 * turn to show what each costs (FeatureSteps), "tuning" tries candidate settings (TuningSteps), and "shadows" looks for what
 * makes far shadows expensive (ShadowSteps). "floor" shows how fast it can get at best (FloorSteps), and "effects" which effects
 * to cut (EffectSteps). Settings are restored after every step.
 *
 * Each run writes Saved/Profiling/VRPerf/<label>_<run>_<timestamp>.csv. Summarise the files with
 * DevNotes/Claude/Performance/vrperf.py.
 *
 * The *Ms columns are the same values as "stat unit". They only exclude waits that Unreal knows about, so time UEVR spends
 * blocked in the headset runtime (e.g. xrWaitFrame) is counted as work. The *CpuMs columns are the CPU time Windows actually
 * gave each thread, so use those to see which thread is busy.
 *
 * RenderMs is often just the whole frame time: the engine reports that when its recorded render idle time exceeds the frame.
 *
 * Position (cm), aim and time of day are recorded every frame, so a run can also be made while playing normally. In VR the aim
 * follows UEVR's aim source (normally the right controller), not the headset. "vrperf.py <label> --places" lists the slowest spots.
 *
 * Users may be asked to run this and send the file, so it stays unintrusive: it only reads the game process's own state (through
 * engine and game APIs, plus CPU time queries on the current thread or process) and writes into the game's Saved folder.
 * Don't add registry, file, process or network access outside that.
 */

#include "CoreMinimal.h"

#if !UE_SERVER

#include "Camera/PlayerCameraManager.h"
#include "Components/DirectionalLightComponent.h"
#include "DynamicRHI.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "FGChatManager.h"
#include "FGGameUserSettings.h"
#include "FGTimeSubsystem.h"
#include "GameFramework/GameStateBase.h"
#include "GameFramework/PlayerController.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformMemory.h"
#include "HAL/PlatformMisc.h"
#include "Kismet/GameplayStatics.h"
#include "Misc/App.h"
#include "Misc/CommandLine.h"
#include "Misc/CoreDelegates.h"
#include "Misc/DateTime.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "ModLoading/ModLoadingLibrary.h"
#include "Subsystem/ModSubsystem.h"
#include "RenderingThread.h"
#include "RenderTimer.h"
#include "RHICommandList.h"
#include "RHIStats.h"
#include "Sound/SoundBase.h"
#include "UEVREnhancements.h"
#include "UEVREnhancements_UEVRBridge.h"
#include "UObject/UObjectIterator.h"

#include <atomic>

#if PLATFORM_WINDOWS
#include "Windows/AllowWindowsPlatformTypes.h"
#include <intrin.h>
#include <windows.h>
#include "Windows/HideWindowsPlatformTypes.h"
#endif

namespace VRPerf {

/** Settings recorded in each file's header, so every run documents its own setup. */
static const TCHAR* const LoggedCVars[] = {
  TEXT("r.ScreenPercentage"),
  TEXT("r.AntiAliasingMethod"),
  TEXT("r.HZBOcclusion"),
  TEXT("r.AllowOcclusionQueries"),
  TEXT("r.InstanceCulling.OcclusionCull"),
  TEXT("r.OneFrameThreadLag"),
  TEXT("r.VSync"),
  TEXT("t.MaxFPS"),
  TEXT("r.StaticMeshLODDistanceScale"),
  TEXT("r.SkeletalMeshLODBias"),
  TEXT("r.ViewDistanceScale"),
  TEXT("foliage.LODDistanceScale"),
  TEXT("foliage.DitheredLOD"),
  TEXT("grass.CullDistanceScale"),
  TEXT("grass.densityScale"),
  TEXT("r.ShadowQuality"),
  TEXT("r.Shadow.Virtual.Enable"),
  TEXT("r.Shadow.CSM.MaxCascades"),
  TEXT("r.Shadow.DistanceScale"),
  TEXT("r.Shadow.RadiusThreshold"),
  TEXT("r.DistanceFieldShadowing"),
  TEXT("r.DFShadowQuality"),
  TEXT("r.DFDistanceScale"),
  TEXT("r.DFFullResolution"),
  TEXT("r.DFShadowCullTileWorldSize"),
  TEXT("r.HeightFieldShadowing"),
  TEXT("r.HFShadowQuality"),
  TEXT("r.DynamicGlobalIlluminationMethod"),
  TEXT("r.ReflectionMethod"),
  TEXT("r.VolumetricCloud"),
  TEXT("r.VolumetricFog"),
  TEXT("r.LightMaxDrawDistanceScale"),
  TEXT("r.Nanite"),
  TEXT("r.Nanite.MaxPixelsPerEdge"),
  TEXT("r.TextureStreaming"),
  TEXT("sg.ViewDistanceQuality"),
  TEXT("sg.ShadowQuality"),
  TEXT("sg.GlobalIlluminationQuality"),
  TEXT("sg.ReflectionQuality"),
  TEXT("sg.PostProcessQuality"),
  TEXT("sg.EffectsQuality"),
  TEXT("sg.FoliageQuality"),
  TEXT("sg.ShadingQuality"),
  TEXT("sg.CloudQuality"),
  TEXT("sg.PoolLightQuality"),
  TEXT("r.NGX.DLSS.Enable"),
  TEXT("r.Streamline.DLSSG.Enable"),
  TEXT("r.FidelityFX.FSR.Enabled"),
  TEXT("r.FidelityFX.FI.Enabled"),
  TEXT("r.XeSS.Enabled"),
};

struct FSweepStep {
  const TCHAR* Name;
  /** Space separated name=value pairs */
  const TCHAR* Settings;
};

/** Base is repeated so that drift during the sweep shows up as a spread between its runs. */
static const FSweepStep FeatureSteps[] = {
  {TEXT("Base"), TEXT("")},
  {TEXT("NoShadows"), TEXT("r.ShadowQuality=0")},
  {TEXT("NoDFShadows"), TEXT("r.DistanceFieldShadowing=0")},
  {TEXT("NoDFAO"), TEXT("r.DistanceFieldAO=0")},
  {TEXT("NoSSAO"), TEXT("r.AmbientOcclusionLevels=0")},
  {TEXT("NoReflections"), TEXT("r.ReflectionMethod=0 r.SSR.Quality=0")},
  {TEXT("Base"), TEXT("")},
  {TEXT("NoClouds"), TEXT("r.VolumetricCloud=0")},
  {TEXT("NoFog"), TEXT("r.Fog=0 r.LightShaftQuality=0")},
  {TEXT("FewerLights"), TEXT("r.LightMaxDrawDistanceScale=0.01")},
  {TEXT("NoTranslucentLighting"), TEXT("r.TranslucentLightingVolume=0")},
  {TEXT("NoPostFX"), TEXT("r.BloomQuality=0 r.LensFlareQuality=0 r.DepthOfFieldQuality=0 r.MotionBlurQuality=0 r.Tonemapper.Quality=0")},
  {TEXT("Base"), TEXT("")},
  {TEXT("NoUpscaler"), TEXT("r.AntiAliasingMethod=0")},
  {TEXT("LowRes"), TEXT("r.ScreenPercentage=50")},
  {TEXT("NoDetailBoost"), TEXT("r.StaticMeshLODDistanceScale=1 r.SkeletalMeshLODBias=0 foliage.LODDistanceScale=1")},
  {TEXT("LowLOD"), TEXT("r.StaticMeshLODDistanceScale=8 r.SkeletalMeshLODBias=2 foliage.LODDistanceScale=0.25")},
  {TEXT("ShortView"), TEXT("r.ViewDistanceScale=0.4")},
  {TEXT("Base"), TEXT("")},
  {TEXT("AllOff"), TEXT("r.ShadowQuality=0 r.DistanceFieldShadowing=0 r.DistanceFieldAO=0 r.AmbientOcclusionLevels=0 r.ReflectionMethod=0 r.SSR.Quality=0 r.VolumetricCloud=0 r.Fog=0 r.LightShaftQuality=0 r.LightMaxDrawDistanceScale=0.01 r.TranslucentLightingVolume=0 r.BloomQuality=0 r.LensFlareQuality=0 r.DepthOfFieldQuality=0 r.MotionBlurQuality=0 r.Tonemapper.Quality=0")},
  {TEXT("Base"), TEXT("")},
};

/** Candidate settings to ship. The occlusion steps only apply in VR if UEVR's Disable HZBOcclusion and Disable Instance Culling are off. */
static const FSweepStep TuningSteps[] = {
  {TEXT("Base"), TEXT("")},
  {TEXT("StaticLOD025"), TEXT("r.StaticMeshLODDistanceScale=0.25")},
  {TEXT("StaticLOD047"), TEXT("r.StaticMeshLODDistanceScale=0.47")},
  {TEXT("StaticLOD1"), TEXT("r.StaticMeshLODDistanceScale=1")},
  {TEXT("FoliageLOD1"), TEXT("foliage.LODDistanceScale=1")},
  {TEXT("Base"), TEXT("")},
  {TEXT("HZB"), TEXT("r.HZBOcclusion=1")},
  {TEXT("HZBInstance"), TEXT("r.HZBOcclusion=1 r.InstanceCulling.OcclusionCull=1")},
  {TEXT("Base"), TEXT("")},
  {TEXT("DFShadowsLow"), TEXT("r.DFShadowQuality=1")},
  {TEXT("FewerShadowCasters"), TEXT("r.Shadow.RadiusThreshold=0.1")},
  {TEXT("ShadowsMedium"), TEXT("r.ShadowQuality=3 r.Shadow.CSM.MaxCascades=1 r.Shadow.RadiusThreshold=0.1 r.Shadow.DistanceScale=0.75 r.DFShadowQuality=1")},
  {TEXT("Base"), TEXT("")},
  {TEXT("NewLow"), TEXT("r.StaticMeshLODDistanceScale=0.47 r.SkeletalMeshLODBias=0 foliage.LODDistanceScale=2.1")},
  {TEXT("NewLowOcclusion"), TEXT("r.StaticMeshLODDistanceScale=0.47 r.SkeletalMeshLODBias=0 foliage.LODDistanceScale=2.1 r.HZBOcclusion=1 r.InstanceCulling.OcclusionCull=1")},
  {TEXT("NewLowShadows"), TEXT("r.StaticMeshLODDistanceScale=0.47 r.SkeletalMeshLODBias=0 foliage.LODDistanceScale=2.1 r.HZBOcclusion=1 r.InstanceCulling.OcclusionCull=1 r.DFShadowQuality=1 r.Shadow.RadiusThreshold=0.1")},
  {TEXT("NewLowNoDFShadows"), TEXT("r.StaticMeshLODDistanceScale=0.47 r.SkeletalMeshLODBias=0 foliage.LODDistanceScale=2.1 r.HZBOcclusion=1 r.InstanceCulling.OcclusionCull=1 r.DistanceFieldShadowing=0")},
  {TEXT("Base"), TEXT("")},
};

/**
 * Far shadows are traced through distance fields: meshes and terrain separately, out to the sun's shadow distance. The game's
 * Shadow Distance option isn't a console variable, so test that with VRPerf.Start (see DescribeSun).
 */
static const FSweepStep ShadowSteps[] = {
  {TEXT("Base"), TEXT("")},
  {TEXT("NoMesh"), TEXT("r.DistanceFieldShadowing=0")},
  {TEXT("NoTerrain"), TEXT("r.HeightFieldShadowing=0")},
  {TEXT("NoFar"), TEXT("r.DistanceFieldShadowing=0 r.HeightFieldShadowing=0")},
  {TEXT("Base"), TEXT("")},
  {TEXT("Distance075"), TEXT("r.DFDistanceScale=0.75")},
  {TEXT("Distance05"), TEXT("r.DFDistanceScale=0.5")},
  {TEXT("Distance025"), TEXT("r.DFDistanceScale=0.25")},
  {TEXT("Base"), TEXT("")},
  {TEXT("Tiles400"), TEXT("r.DFShadowCullTileWorldSize=400")},
  {TEXT("Tiles800"), TEXT("r.DFShadowCullTileWorldSize=800")},
  {TEXT("Distance05Tiles400"), TEXT("r.DFDistanceScale=0.5 r.DFShadowCullTileWorldSize=400")},
  {TEXT("Base"), TEXT("")},
};

/**
 * Finds the lowest frame time that settings alone can reach. Each Cut step also keeps the cuts before it.
 * CutAll is far uglier than anything we would ship: it shows the cost that is left once everything adjustable is gone.
 */
static const FSweepStep FloorSteps[] = {
  {TEXT("Base"), TEXT("")},
  {TEXT("Nanite2"), TEXT("r.Nanite.MaxPixelsPerEdge=2")},
  {TEXT("Nanite4"), TEXT("r.Nanite.MaxPixelsPerEdge=4")},
  {TEXT("Base"), TEXT("")},
  {TEXT("CutFar"), TEXT("r.DistanceFieldShadowing=0 r.HeightFieldShadowing=0")},
  {TEXT("CutLOD"), TEXT("r.DistanceFieldShadowing=0 r.HeightFieldShadowing=0 r.StaticMeshLODDistanceScale=1")},
  {TEXT("CutShadows"), TEXT("r.DistanceFieldShadowing=0 r.HeightFieldShadowing=0 r.StaticMeshLODDistanceScale=1 r.ShadowQuality=0")},
  {TEXT("CutEffects"), TEXT("r.DistanceFieldShadowing=0 r.HeightFieldShadowing=0 r.StaticMeshLODDistanceScale=1 r.ShadowQuality=0 r.DistanceFieldAO=0 r.AmbientOcclusionLevels=0 r.ReflectionMethod=0 r.SSR.Quality=0 r.VolumetricCloud=0 r.Fog=0 r.LightShaftQuality=0 r.LightMaxDrawDistanceScale=0.01 r.TranslucentLightingVolume=0 r.BloomQuality=0 r.LensFlareQuality=0 r.DepthOfFieldQuality=0 r.MotionBlurQuality=0 r.Tonemapper.Quality=0")},
  {TEXT("CutNanite"), TEXT("r.DistanceFieldShadowing=0 r.HeightFieldShadowing=0 r.StaticMeshLODDistanceScale=1 r.ShadowQuality=0 r.DistanceFieldAO=0 r.AmbientOcclusionLevels=0 r.ReflectionMethod=0 r.SSR.Quality=0 r.VolumetricCloud=0 r.Fog=0 r.LightShaftQuality=0 r.LightMaxDrawDistanceScale=0.01 r.TranslucentLightingVolume=0 r.BloomQuality=0 r.LensFlareQuality=0 r.DepthOfFieldQuality=0 r.MotionBlurQuality=0 r.Tonemapper.Quality=0 r.Nanite.MaxPixelsPerEdge=4")},
  {TEXT("CutRes"), TEXT("r.DistanceFieldShadowing=0 r.HeightFieldShadowing=0 r.StaticMeshLODDistanceScale=1 r.ShadowQuality=0 r.DistanceFieldAO=0 r.AmbientOcclusionLevels=0 r.ReflectionMethod=0 r.SSR.Quality=0 r.VolumetricCloud=0 r.Fog=0 r.LightShaftQuality=0 r.LightMaxDrawDistanceScale=0.01 r.TranslucentLightingVolume=0 r.BloomQuality=0 r.LensFlareQuality=0 r.DepthOfFieldQuality=0 r.MotionBlurQuality=0 r.Tonemapper.Quality=0 r.Nanite.MaxPixelsPerEdge=4 r.ScreenPercentage=33")},
  {TEXT("CutAll"), TEXT("r.DistanceFieldShadowing=0 r.HeightFieldShadowing=0 r.StaticMeshLODDistanceScale=8 r.ShadowQuality=0 r.DistanceFieldAO=0 r.AmbientOcclusionLevels=0 r.ReflectionMethod=0 r.SSR.Quality=0 r.VolumetricCloud=0 r.Fog=0 r.LightShaftQuality=0 r.LightMaxDrawDistanceScale=0.01 r.TranslucentLightingVolume=0 r.BloomQuality=0 r.LensFlareQuality=0 r.DepthOfFieldQuality=0 r.MotionBlurQuality=0 r.Tonemapper.Quality=0 r.Nanite.MaxPixelsPerEdge=4 r.ScreenPercentage=33")},
  {TEXT("Base"), TEXT("")},
};

/** Finds which effects are worth cutting, with a Base run near each one. Mesh LODs and near shadows stay as they are. */
static const FSweepStep EffectSteps[] = {
  {TEXT("Base"), TEXT("")},
  {TEXT("NoClouds"), TEXT("r.VolumetricCloud=0")},
  {TEXT("NoFog"), TEXT("r.Fog=0 r.LightShaftQuality=0")},
  {TEXT("Base"), TEXT("")},
  {TEXT("NoDFAO"), TEXT("r.DistanceFieldAO=0")},
  {TEXT("NoSSAO"), TEXT("r.AmbientOcclusionLevels=0")},
  {TEXT("Base"), TEXT("")},
  {TEXT("NoReflections"), TEXT("r.ReflectionMethod=0 r.SSR.Quality=0")},
  {TEXT("NoTranslucentLighting"), TEXT("r.TranslucentLightingVolume=0")},
  {TEXT("Base"), TEXT("")},
  {TEXT("FewerLights"), TEXT("r.LightMaxDrawDistanceScale=0.01")},
  {TEXT("NoPostFX"), TEXT("r.BloomQuality=0 r.LensFlareQuality=0 r.DepthOfFieldQuality=0 r.MotionBlurQuality=0 r.Tonemapper.Quality=0")},
  {TEXT("Base"), TEXT("")},
  {TEXT("NoEffects"), TEXT("r.VolumetricCloud=0 r.Fog=0 r.LightShaftQuality=0 r.DistanceFieldAO=0 r.AmbientOcclusionLevels=0 r.ReflectionMethod=0 r.SSR.Quality=0 r.TranslucentLightingVolume=0 r.LightMaxDrawDistanceScale=0.01 r.BloomQuality=0 r.LensFlareQuality=0 r.DepthOfFieldQuality=0 r.MotionBlurQuality=0 r.Tonemapper.Quality=0")},
  {TEXT("NoEffectsOrFar"), TEXT("r.VolumetricCloud=0 r.Fog=0 r.LightShaftQuality=0 r.DistanceFieldAO=0 r.AmbientOcclusionLevels=0 r.ReflectionMethod=0 r.SSR.Quality=0 r.TranslucentLightingVolume=0 r.LightMaxDrawDistanceScale=0.01 r.BloomQuality=0 r.LensFlareQuality=0 r.DepthOfFieldQuality=0 r.MotionBlurQuality=0 r.Tonemapper.Quality=0 r.DistanceFieldShadowing=0 r.HeightFieldShadowing=0")},
  {TEXT("Base"), TEXT("")},
};

struct FFrameSample {
  double Time = 0.0;
  float Frame = 0.f;
  float Game = 0.f;
  float GameWait = 0.f;
  float Render = 0.f;
  float RenderWait = 0.f;
  float RHI = 0.f;
  float GPU = 0.f;
  uint64 GameCycles = 0;
  uint64 RenderCycles = 0;
  uint64 RHICycles = 0;
  uint64 ProcessCycles = 0;
  int32 DrawCalls = 0;
  int32 Primitives = 0;
  FVector3f Position = FVector3f::ZeroVector;
  float AimPitch = 0.f;
  float AimYaw = 0.f;
  /** In hours, 0 to 24, or -1 if unknown */
  float TimeOfDay = -1.f;
};

/** Running CPU cycle totals, as reported by the OS. */
struct FCycleTotals {
  uint64 Game = 0;
  uint64 Render = 0;
  uint64 RHI = 0;
  uint64 Process = 0;
};

class FLogger {
public:
  void Start(const FString& InLabel, float InSeconds, float InSettle, int32 InRuns, UWorld* InWorld) {
    Stop();
    Begin(InLabel, InSeconds, InSettle, InRuns, InWorld);
    Notify(FString::Printf(TEXT("'%s': %d run(s) of %.0f s, starting in %.0f s"), *Label, Runs, Seconds, InSettle));
  }

  void Sweep(const FString& InLabel, TConstArrayView<FSweepStep> InSteps, float InSeconds, float InSettle, UWorld* InWorld) {
    Stop();
    // Entering the command opened the console and shows a message, so allow longer for the first step
    const float FirstSettle = FMath::Max(InSettle, 10.f);
    Begin(InLabel, InSeconds, FirstSettle, 1, InWorld);
    SweepSteps = InSteps;
    SweepLabel = Label;
    SweepSettle = InSettle;
    SweepIndex = 0;
    ApplySweepStep();
    const int32 NumSteps = SweepSteps.Num();
    Notify(FString::Printf(TEXT("'%s': sweeping %d steps, about %.0f s in total. The picture will change."), *SweepLabel, NumSteps,
      FirstSettle + NumSteps * InSeconds + (NumSteps - 1) * InSettle));
  }

  /** Stops logging, saving the current run if there is one. */
  void Stop() {
    if (!EndFrameHandle.IsValid()) {
      return;
    }
    FCoreDelegates::OnEndFrame.Remove(EndFrameHandle);
    EndFrameHandle.Reset();
    if (bRecording) {
      SaveRun();
    }
    RestoreSettings();
    Samples.Empty();
    Notify(FString::Printf(TEXT("'%s' finished: %d run(s) saved to %s"), SweepIndex == INDEX_NONE ? *Label : *SweepLabel, RunsSaved,
      *FPaths::ConvertRelativePathToFull(GetSaveDir())));
    SweepIndex = INDEX_NONE;
    PlaySound(TEXT("/UEVREnhancements/Sounds/Floating_UI_Close-002.Floating_UI_Close-002"));
  }

  /** Shows a message in the game's chat as well as the log. Never call this while recording, as drawing it costs time. */
  static void Notify(const FString& Message, UWorld* InWorld) {
    UE_LOG(UEVREnhancements, Display, TEXT("[VRPerf] %s"), *Message);
    if (AFGChatManager* Chat = InWorld ? AFGChatManager::Get(InWorld) : nullptr) {
      FChatMessageStruct ChatMessage;
      ChatMessage.MessageType = EFGChatMessageType::CMT_CustomMessage;
      ChatMessage.MessageSender = INVTEXT("VRPerf");
      ChatMessage.MessageText = FText::FromString(Message);
      // Without a timestamp the chat treats the message as too old to show
      const AGameStateBase* GameState = InWorld->GetGameState();
      ChatMessage.ServerTimeStamp = GameState ? GameState->GetServerWorldTimeSeconds() : 0.0;
      Chat->AddChatMessageToReceived(ChatMessage);
    }
  }

private:
  static FString GetSaveDir() { return FPaths::ProfilingDir() / TEXT("VRPerf"); }

  /** Plays one of the mod's UI sounds, so the start and end can be heard with the headset on. */
  void PlaySound(const TCHAR* SoundPath) const {
    UWorld* CurrentWorld = World.Get();
    USoundBase* Sound = CurrentWorld ? LoadObject<USoundBase>(nullptr, SoundPath) : nullptr;
    if (Sound) {
      UGameplayStatics::PlaySound2D(CurrentWorld, Sound);
    }
  }

  void Notify(const FString& Message) const { Notify(Message, World.Get()); }

  void Begin(const FString& InLabel, float InSeconds, float InSettle, int32 InRuns, UWorld* InWorld) {
    Label = FPaths::MakeValidFileName(InLabel, TEXT('_'));
    Seconds = InSeconds;
    Runs = InRuns;
    Run = 0;
    RunsSaved = 0;
    World = InWorld;
    TimeOfDay = InWorld ? AFGTimeOfDaySubsystem::Get(InWorld) : nullptr;
    RecordStart = FPlatformTime::Seconds() + InSettle;
    bRecording = false;

    // Get the render and RHI thread totals going before the first run, in case there's no settle time
    QueueThreadReads();
    FlushRenderingCommands();
    EndFrameHandle = FCoreDelegates::OnEndFrame.AddRaw(this, &FLogger::OnEndFrame);
    PlaySound(TEXT("/UEVREnhancements/Sounds/Floating_UI_Open-002.Floating_UI_Open-002"));
  }

  void ApplySweepStep() {
    const FSweepStep& Step = SweepSteps[SweepIndex];
    Label = FString::Printf(TEXT("%s-%s"), *SweepLabel, Step.Name);
    Run = 0;

    TArray<FString> Pairs;
    FString(Step.Settings).ParseIntoArrayWS(Pairs);
    for (const FString& Pair : Pairs) {
      FString Name, Value;
      Pair.Split(TEXT("="), &Name, &Value);
      IConsoleVariable* CVar = IConsoleManager::Get().FindConsoleVariable(*Name);
      ChangedSettings.Add({Name, Value, CVar, CVar ? CVar->GetString() : FString(), CVar ? static_cast<uint32>(CVar->GetFlags() & ECVF_SetByMask) : 0u});
      if (CVar) {
        CVar->Set(*Value, ECVF_SetByConsole);
      }
    }
  }

  void RestoreSettings() {
    for (const FChangedSetting& Setting : ChangedSettings) {
      if (!Setting.CVar) {
        continue;
      }
      // Drop our console-priority value, so the game's own settings can still change it afterwards
      if (Setting.OriginalSetBy != ECVF_SetByConsole) {
        Setting.CVar->Unset(ECVF_SetByConsole);
      }
      if (Setting.CVar->GetString() != Setting.Original) {
        Setting.CVar->Set(*Setting.Original, ECVF_SetByConsole);
      }
    }
    ChangedSettings.Reset();
  }

  /** The current step's settings with their live values, as UEVR or the game may have changed them back. */
  FString DescribeSweepStep() const {
    FString Result;
    for (const FChangedSetting& Setting : ChangedSettings) {
      const FString Actual = Setting.CVar ? Setting.CVar->GetString() : TEXT("missing");
      const bool bApplied = Setting.CVar && FCString::Atof(*Actual) == FCString::Atof(*Setting.Wanted);
      Result += FString::Printf(TEXT("%s=%s%s "), *Setting.Name, *Actual, bApplied ? TEXT("") : TEXT("(NOT APPLIED)"));
    }
    return Result.TrimEnd();
  }

  void OnEndFrame() {
    const double Now = FPlatformTime::Seconds();
    QueueThreadReads();

    if (!bRecording) {
      if (Now >= RecordStart) {
        BeginRun();
      }
      return;
    }

    const FCycleTotals Totals = ReadCycles();

    FFrameSample& Sample = Samples.AddDefaulted_GetRef();
    Sample.Time = Now - RunStart;
    Sample.Frame = (Now - LastTime) * 1000.0;
    Sample.Game = FPlatformTime::ToMilliseconds(GGameThreadTime);
    Sample.GameWait = FPlatformTime::ToMilliseconds(GGameThreadWaitTime);
    Sample.Render = FPlatformTime::ToMilliseconds(GRenderThreadTime);
    Sample.RenderWait = FPlatformTime::ToMilliseconds(GRenderThreadWaitTime);
    Sample.RHI = FPlatformTime::ToMilliseconds(GRHIThreadTime);
    Sample.GPU = FPlatformTime::ToMilliseconds(RHIGetGPUFrameCycles());
    Sample.GameCycles = Totals.Game - LastTotals.Game;
    Sample.RenderCycles = Totals.Render - LastTotals.Render;
    Sample.RHICycles = Totals.RHI - LastTotals.RHI;
    Sample.ProcessCycles = Totals.Process - LastTotals.Process;
    Sample.DrawCalls = GNumDrawCallsRHI[0];
    Sample.Primitives = GNumPrimitivesDrawnRHI[0];
    ReadPlace(Sample);

    LastTime = Now;
    LastTotals = Totals;

    if (Now - RunStart >= Seconds) {
      SaveRun();
      if (SweepIndex != INDEX_NONE && SweepIndex + 1 < SweepSteps.Num()) {
        RestoreSettings();
        ++SweepIndex;
        ApplySweepStep();
        RecordStart = FPlatformTime::Seconds() + SweepSettle;
      } else if (Run >= Runs) {
        Stop();
      } else {
        // Saving causes a hitch, so let it pass before the next run
        RecordStart = FPlatformTime::Seconds() + 2.0;
      }
    }
  }

  void BeginRun() {
    ++Run;
    bRecording = true;
    Samples.Reset();
    // Sized for 250 FPS, so the array doesn't grow while recording
    Samples.Reserve(FMath::CeilToInt(Seconds * 250.f));
    StartCamera = DescribeCamera();
    LastTotals = ReadCycles();
    StartTicks = ReadTicks();
    RunStart = LastTime = FPlatformTime::Seconds();
    UE_LOG(UEVREnhancements, Display, TEXT("[VRPerf] '%s' run %d/%d recording"), *Label, Run, Runs);
  }

  void SaveRun() {
    bRecording = false;

    // CPU cycle counts run at the timestamp counter's rate. Measure that rate over the run to convert them to time.
    const double Elapsed = FPlatformTime::Seconds() - RunStart;
    const uint64 Ticks = ReadTicks() - StartTicks;
    const double MsPerCycle = Ticks > 0 ? Elapsed * 1000.0 / static_cast<double>(Ticks) : 0.0;

    TStringBuilder<4096> Header;
    Header.Appendf(TEXT("# label=%s\n# run=%d/%d\n# date=%s\n"), *Label, Run, Runs, *FDateTime::Now().ToString(TEXT("%Y-%m-%d %H:%M:%S")));
    Header.Appendf(TEXT("# game_build=%s\n# command_line=%s\n"), FApp::GetBuildVersion(), FCommandLine::GetForLogging());
    Header.Appendf(TEXT("# uevr=%s\n"), *DescribeUEVR());
    Header.Appendf(TEXT("%s"), *DescribeVersionCheck());
    Header.Appendf(TEXT("%s"), *DescribeMods());
    Header.Appendf(TEXT("%s"), *DescribeSystem());
    Header.Appendf(TEXT("# upscaler=%s\n"), *DescribeUpscaler());
    Header.Appendf(TEXT("# position_aim_start=%s\n# position_aim_end=%s\n"), *StartCamera, *DescribeCamera());
    Header.Appendf(TEXT("# sun=%s\n"), *DescribeSun());
    Header.Appendf(TEXT("# rhi_thread=%s\n"), IsRHIThreadRunning() ? TEXT("dedicated") : (IsRunningRHIInSeparateThread() ? TEXT("tasks") : TEXT("none")));
    if (SweepIndex != INDEX_NONE) {
      Header.Appendf(TEXT("# sweep=%s\n"), *DescribeSweepStep());
    }
    for (const TCHAR* Name : LoggedCVars) {
      const IConsoleVariable* CVar = IConsoleManager::Get().FindConsoleVariable(Name);
      Header.Appendf(TEXT("# cvar.%s=%s\n"), Name, CVar ? *CVar->GetString() : TEXT("n/a"));
    }

    FString Csv(Header.ToString());
    Csv.Reserve(Csv.Len() + Samples.Num() * 168);
    Csv += TEXT("Time,FrameMs,GameMs,GameWaitMs,RenderMs,RenderWaitMs,RHIMs,GPUMs,GameCpuMs,RenderCpuMs,RHICpuMs,ProcessCpuMs,DrawCalls,Primitives,PosX,PosY,PosZ,AimPitch,AimYaw,TimeOfDay\n");
    for (const FFrameSample& Sample : Samples) {
      Csv.Appendf(TEXT("%.4f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%d,%d,%.0f,%.0f,%.0f,%.1f,%.1f,%.3f\n"),
        Sample.Time, Sample.Frame, Sample.Game, Sample.GameWait, Sample.Render, Sample.RenderWait, Sample.RHI, Sample.GPU,
        Sample.GameCycles * MsPerCycle, Sample.RenderCycles * MsPerCycle, Sample.RHICycles * MsPerCycle, Sample.ProcessCycles * MsPerCycle,
        Sample.DrawCalls, Sample.Primitives, Sample.Position.X, Sample.Position.Y, Sample.Position.Z, Sample.AimPitch, Sample.AimYaw,
        Sample.TimeOfDay);
    }

    const FString Path = FPaths::ConvertRelativePathToFull(GetSaveDir() /
      FString::Printf(TEXT("%s_%d_%s.csv"), *Label, Run, *FDateTime::Now().ToString(TEXT("%Y%m%d-%H%M%S"))));
    if (FFileHelper::SaveStringToFile(Csv, *Path, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM)) {
      ++RunsSaved;
      UE_LOG(UEVREnhancements, Display, TEXT("[VRPerf] '%s' run %d/%d: %d frames, %.1f FPS average, saved to %s"),
        *Label, Run, Runs, Samples.Num(), Elapsed > 0.0 ? Samples.Num() / Elapsed : 0.0, *Path);
    } else {
      UE_LOG(UEVREnhancements, Error, TEXT("[VRPerf] Could not write %s"), *Path);
    }
  }

  const APlayerCameraManager* GetCamera() const {
    const UWorld* CurrentWorld = World.Get();
    const APlayerController* Player = CurrentWorld ? CurrentWorld->GetFirstPlayerController() : nullptr;
    return Player ? Player->PlayerCameraManager.Get() : nullptr;
  }

  /** Records where the player is and the in-game time. */
  void ReadPlace(FFrameSample& Sample) {
    if (const APlayerCameraManager* Camera = GetCamera()) {
      const FRotator Aim = Camera->GetCameraRotation();
      Sample.Position = FVector3f(Camera->GetCameraLocation());
      Sample.AimPitch = static_cast<float>(FRotator::NormalizeAxis(Aim.Pitch));
      Sample.AimYaw = static_cast<float>(FRotator::NormalizeAxis(Aim.Yaw));
    }
    if (const AFGTimeOfDaySubsystem* TimeSubsystem = TimeOfDay.Get()) {
      Sample.TimeOfDay = TimeSubsystem->GetTimeOfDayHours();
    }
  }

  /** Where the run was measured. In VR the rotation follows UEVR's aim source (normally the right controller), not the headset. */
  FString DescribeCamera() const {
    const APlayerCameraManager* Camera = GetCamera();
    return Camera ? FString::Printf(TEXT("%s %s"), *Camera->GetCameraLocation().ToCompactString(), *Camera->GetCameraRotation().ToCompactString()) : TEXT("n/a");
  }

  /** Shadow distances of the world's directional lights, which the game can change without using console variables. */
  FString DescribeSun() const {
    FString Result;
    for (TObjectIterator<UDirectionalLightComponent> It; It; ++It) {
      if (It->GetWorld() == World.Get() && It->IsRegistered() && It->IsVisible()) {
        Result += FString::Printf(TEXT("%s: intensity=%.2f df_shadows=%d df_shadow_distance=%.0f trace_distance=%.0f csm_distance=%.0f; "),
          *GetNameSafe(It->GetOwner()), It->Intensity, It->bUseRayTracedDistanceFieldShadows ? 1 : 0, It->DistanceFieldShadowDistance,
          It->TraceDistance, It->DynamicShadowDistanceMovableLight);
      }
    }
    return Result.IsEmpty() ? TEXT("none") : Result.TrimEnd();
  }

  static FString DescribeUEVR() {
    for (TObjectIterator<UUEVREnhancements_UEVRBridge> It; It; ++It) {
      if (!It->IsTemplate() && It->IsInitialised) {
        return FString::Printf(TEXT("%s %s %s profile=%s api=%s"), *It->UEVRBranch, *It->UEVRCommitHash, *It->UEVRBuildDate, *It->ProfileVersion,
          *It->APIVersion);
      }
    }
    return TEXT("not injected");
  }

  /**
   * Repeats VRCoordinatorSystem's CheckModUpdated test, which shows the update popup: its UEVRProfileVersion must equal the
   * profile's version, UEVR must pass the bridge's CheckUEVRVersion with its UEVRAPIVersion, UEVRCommitHash and UEVRBuildDate,
   * and VRNetEnabled must be true. Reads the Blueprint's variables by name, so it reports n/a if they are renamed.
   */
  FString DescribeVersionCheck() const {
    const AModSubsystem* Coordinator = nullptr;
    for (TObjectIterator<AModSubsystem> It; It; ++It) {
      if (!It->IsTemplate() && It->GetWorld() == World.Get() && It->GetClass()->GetName().StartsWith(TEXT("VRCoordinatorSystem"))) {
        Coordinator = *It;
        break;
      }
    }
    UUEVREnhancements_UEVRBridge* Bridge = nullptr;
    for (TObjectIterator<UUEVREnhancements_UEVRBridge> It; It; ++It) {
      if (!It->IsTemplate() && It->IsInitialised) {
        Bridge = *It;
        break;
      }
    }
    if (!Coordinator) {
      return TEXT("# version_check=n/a (no VRCoordinatorSystem)\n");
    }

    auto ReadString = [Coordinator](const TCHAR* Name) -> FString {
      const FStrProperty* Property = FindFProperty<FStrProperty>(Coordinator->GetClass(), Name);
      return Property ? Property->GetPropertyValue_InContainer(Coordinator) : TEXT("n/a");
    };
    const FBoolProperty* NetProperty = FindFProperty<FBoolProperty>(Coordinator->GetClass(), TEXT("VRNetEnabled"));
    const FString NetEnabled = NetProperty ? (NetProperty->GetPropertyValue_InContainer(Coordinator) ? TEXT("true") : TEXT("false")) : TEXT("n/a");

    const FString WantProfile = ReadString(TEXT("UEVRProfileVersion"));
    const FString WantAPI = ReadString(TEXT("UEVRAPIVersion"));
    const FString WantCommit = ReadString(TEXT("UEVRCommitHash"));
    const FString WantDate = ReadString(TEXT("UEVRBuildDate"));

    FString ProfileResult = TEXT("n/a (not injected)");
    FString UEVRResult = TEXT("n/a (not injected)");
    if (Bridge) {
      ProfileResult = Bridge->ProfileVersion == WantProfile ? TEXT("ok") : FString::Printf(TEXT("MISMATCH (has %s)"), *Bridge->ProfileVersion);
      bool bValid = false;
      Bridge->CheckUEVRVersion(WantAPI, WantCommit, WantDate, bValid);
      UEVRResult = bValid ? TEXT("ok") : TEXT("TOO OLD");
    }
    return FString::Printf(TEXT("# version_check=profile %s, uevr %s, vrnet_enabled %s\n")
      TEXT("# version_expected=profile %s, mod %s, uevr api>=%s or commit %s, build date>=%s\n"),
      *ProfileResult, *UEVRResult, *NetEnabled, *WantProfile, *ReadString(TEXT("ModVersion")), *WantAPI, *WantCommit, *WantDate);
  }

  /** This mod's version, then every loaded mod as reported by SML, to spot outdated or mismatched installs. */
  FString DescribeMods() const {
    const UWorld* CurrentWorld = World.Get();
    const UGameInstance* GameInstance = CurrentWorld ? CurrentWorld->GetGameInstance() : nullptr;
    UModLoadingLibrary* ModLoading = GameInstance ? GameInstance->GetSubsystem<UModLoadingLibrary>() : nullptr;
    if (!ModLoading) {
      return TEXT("# mod_version=n/a\n# mods=n/a\n");
    }
    FModInfo ThisMod;
    const FString ModVersion = ModLoading->GetLoadedModInfo(TEXT("UEVREnhancements"), ThisMod) ? ThisMod.Version.ToString() : TEXT("n/a");
    TArray<FModInfo> Mods = ModLoading->GetLoadedMods();
    Mods.Sort([](const FModInfo& A, const FModInfo& B) { return A.Name < B.Name; });
    TArray<FString> Entries;
    for (const FModInfo& Mod : Mods) {
      Entries.Add(FString::Printf(TEXT("%s %s"), *Mod.Name, *Mod.Version.ToString()));
    }
    return FString::Printf(TEXT("# mod_version=%s\n# mods=%s\n"), *ModVersion, *FString::Join(Entries, TEXT("; ")));
  }

  /** The PC and graphics setup, from the same engine values the game writes to its own log at startup. */
  static FString DescribeSystem() {
    const FPlatformMemoryConstants& Memory = FPlatformMemory::GetConstants();
    FTextureMemoryStats VideoMemory;
    RHIGetTextureMemoryStats(VideoMemory);
    FString OSLabel, OSSubLabel;
    FPlatformMisc::GetOSVersions(OSLabel, OSSubLabel);
    return FString::Printf(TEXT("# os=%s %s [%s]\n# cpu=%s (%d cores, %d threads)\n# ram_gb=%u\n# gpu=%s\n# gpu_driver=%s\n# vram_gb=%.1f\n# rhi=%s\n"),
      *OSLabel, *OSSubLabel, *FPlatformMisc::GetOSVersion(), *FPlatformMisc::GetCPUBrand().TrimStartAndEnd(), FPlatformMisc::NumberOfCores(),
      FPlatformMisc::NumberOfCoresIncludingHyperthreads(), Memory.TotalPhysicalGB, *GRHIAdapterName, *GRHIAdapterUserDriverVersion,
      VideoMemory.DedicatedVideoMemory / (1024.0 * 1024.0 * 1024.0), GDynamicRHI ? GDynamicRHI->GetName() : TEXT("n/a"));
  }

  /** The upscaler chosen in the game's video options. Its quality mode shows as r.ScreenPercentage. */
  static FString DescribeUpscaler() {
    const UFGGameUserSettings* Settings = UFGGameUserSettings::GetFGGameUserSettings();
    if (!Settings) {
      return TEXT("n/a");
    }
    const int32 Method = Settings->GetIntOptionValue(TEXT("FG.UpScalingMethod"));
    const UEnum* Enum = StaticEnum<EUpscalingMethod>();
    return Enum && Enum->IsValidEnumValue(Method) ? Enum->GetNameStringByValue(Method) : FString::FromInt(Method);
  }

#if PLATFORM_WINDOWS
  /** CPU cycles the current thread has used. Only queries the thread it runs on, so no other thread handles are opened. */
  static uint64 ReadCurrentThread() {
    ULONG64 Cycles = 0;
    return QueryThreadCycleTime(GetCurrentThread(), &Cycles) ? Cycles : 0;
  }

  /**
   * Has the render and RHI threads record their own CPU totals. They pick these up a frame or so later, which doesn't matter as
   * each sample takes the difference between totals. RHI work only stays on one thread when it has a dedicated one.
   */
  void QueueThreadReads() {
    const bool bHasRHIThread = IsRHIThreadRunning();
    ENQUEUE_RENDER_COMMAND(VRPerfReadThreads)([this, bHasRHIThread](FRHICommandListImmediate& RHICmdList) {
      RenderThreadCycles.store(ReadCurrentThread(), std::memory_order_relaxed);
      if (bHasRHIThread) {
        RHICmdList.EnqueueLambda([this](FRHICommandListImmediate&) { RHIThreadCycles.store(ReadCurrentThread(), std::memory_order_relaxed); });
      }
    });
  }

  FCycleTotals ReadCycles() const {
    ULONG64 ProcessCycles = 0;
    QueryProcessCycleTime(GetCurrentProcess(), &ProcessCycles);
    return {ReadCurrentThread(), RenderThreadCycles.load(std::memory_order_relaxed), RHIThreadCycles.load(std::memory_order_relaxed), ProcessCycles};
  }

  static uint64 ReadTicks() { return __rdtsc(); }

  std::atomic<uint64> RenderThreadCycles{0};
  std::atomic<uint64> RHIThreadCycles{0};
#else
  void QueueThreadReads() {}
  FCycleTotals ReadCycles() const { return {}; }
  static uint64 ReadTicks() { return 0; }
#endif

  struct FChangedSetting {
    FString Name;
    FString Wanted;
    IConsoleVariable* CVar;
    FString Original;
    uint32 OriginalSetBy;
  };

  TConstArrayView<FSweepStep> SweepSteps;
  /** Index into SweepSteps, or INDEX_NONE when not sweeping */
  int32 SweepIndex = INDEX_NONE;
  float SweepSettle = 0.f;
  FString SweepLabel;
  TArray<FChangedSetting> ChangedSettings;

  FString Label;
  FString StartCamera;
  TWeakObjectPtr<UWorld> World;
  TWeakObjectPtr<AFGTimeOfDaySubsystem> TimeOfDay;
  float Seconds = 0.f;
  int32 Runs = 0;
  int32 Run = 0;
  int32 RunsSaved = 0;
  bool bRecording = false;
  double RecordStart = 0.0;
  double RunStart = 0.0;
  double LastTime = 0.0;
  uint64 StartTicks = 0;
  FCycleTotals LastTotals;
  TArray<FFrameSample> Samples;
  FDelegateHandle EndFrameHandle;
};

static FLogger Logger;

static FAutoConsoleCommandWithWorldAndArgs StartCommand(
  TEXT("VRPerf.Start"),
  TEXT("Log frame times to Saved/Profiling/VRPerf. Usage: VRPerf.Start <label> [seconds=60] [settle=10] [runs=1]"),
  FConsoleCommandWithWorldAndArgsDelegate::CreateStatic([](const TArray<FString>& Args, UWorld* World) {
    if (Args.Num() < 1) {
      FLogger::Notify(TEXT("Usage: VRPerf.Start <label> [seconds=60] [settle=10] [runs=1]"), World);
      return;
    }
    const float Seconds = Args.IsValidIndex(1) ? FCString::Atof(*Args[1]) : 60.f;
    const float Settle = Args.IsValidIndex(2) ? FCString::Atof(*Args[2]) : 10.f;
    const int32 Runs = Args.IsValidIndex(3) ? FCString::Atoi(*Args[3]) : 1;
    Logger.Start(Args[0], FMath::Clamp(Seconds, 1.f, 600.f), FMath::Clamp(Settle, 0.f, 600.f), FMath::Clamp(Runs, 1, 20), World);
  }));

static FAutoConsoleCommandWithWorldAndArgs SweepCommand(
  TEXT("VRPerf.Sweep"),
  TEXT("Record a series of rendering settings in turn. Usage: VRPerf.Sweep <label> [features|tuning|shadows|floor|effects] [seconds=8] [settle=4]"),
  FConsoleCommandWithWorldAndArgsDelegate::CreateStatic([](const TArray<FString>& Args, UWorld* World) {
    const FString Set = Args.IsValidIndex(1) ? Args[1].ToLower() : TEXT("features");
    TConstArrayView<FSweepStep> Steps;
    if (Set == TEXT("features")) {
      Steps = FeatureSteps;
    } else if (Set == TEXT("tuning")) {
      Steps = TuningSteps;
    } else if (Set == TEXT("shadows")) {
      Steps = ShadowSteps;
    } else if (Set == TEXT("floor")) {
      Steps = FloorSteps;
    } else if (Set == TEXT("effects")) {
      Steps = EffectSteps;
    }
    if (Args.Num() < 1 || Steps.IsEmpty()) {
      FLogger::Notify(TEXT("Usage: VRPerf.Sweep <label> [features|tuning|shadows|floor|effects] [seconds=8] [settle=4]"), World);
      return;
    }
    const float Seconds = Args.IsValidIndex(2) ? FCString::Atof(*Args[2]) : 8.f;
    const float Settle = Args.IsValidIndex(3) ? FCString::Atof(*Args[3]) : 4.f;
    Logger.Sweep(Args[0], Steps, FMath::Clamp(Seconds, 1.f, 120.f), FMath::Clamp(Settle, 1.f, 120.f), World);
  }));

static FAutoConsoleCommand StopCommand(
  TEXT("VRPerf.Stop"),
  TEXT("Stop VRPerf logging and save the current run."),
  FConsoleCommandDelegate::CreateStatic([]() { Logger.Stop(); }));

} // namespace VRPerf

#endif // !UE_SERVER
