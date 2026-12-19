#pragma once

#include "CoreMinimal.h"
#include "Kismet/BlueprintFunctionLibrary.h"
#include "UEVREnhancements_Enumerators.h"
#include "UEVREnhancements_VRControlStruct.h"
#include "UEVREnhancements_VRControllerActions.generated.h"

class UDataTable;
class UInputAction;

/**
 * Controller action mapping: resolves controls to DT_VRControllerMapping rows (forward),
 * finds the controls that trigger an action (reverse, for hints), and handles Left Hand Mode mirroring.
 * All functions are static and stateless: callers pass in an FS_VRControlContext.
 */
UCLASS()
class UEVRENHANCEMENTS_API UUEVREnhancements_VRControllerActions : public UBlueprintFunctionLibrary {
  GENERATED_BODY()

public:
  // ---- Forward lookup ----

    /** Log debug message */
  UFUNCTION(BlueprintCallable, Category = "Default")
  void DebugLog(FString DebugString);

  /**
   * Finds the DT_VRControllerMapping row for a logical control in the given context.
   * Same priority order as the Blueprint GetControllerEvent:
   *   E<EquipID>_  >  Z<ZoneID>_  >  <State>_  >  <GameState>_  >  Default_  >  <State>_<fallback control>
   * @return true if a row was found.
   */
  UFUNCTION(BlueprintCallable, Category = "UEVR Enhancements|Controller Actions")
  static bool GetControllerEvent(const FS_VRControlContext &Context, const FString &Control, FS_VRControlEvent &OutEvent, FName &OutRowName);

  // ---- Reverse lookup (hints) ----

  /**
   * Finds every physical control that triggers Action in the given context (zone rows ignored),
   * sorted best first (Priority high to low, then tap before hold).
   */
  UFUNCTION(BlueprintCallable, Category = "UEVR Enhancements|Controller Actions")
  static TArray<FS_VRControlHint> FindHintsForAction(const FS_VRControlContext &Context, const UInputAction *Action);

  /**
   * Best hint for Action. If PreferHand is Left or Right, a match on that hand wins over higher-priority
   * matches on the other hand (e.g. the hand acting as the mouse). PreferHand None = best overall.
   * @return true if any control triggers Action.
   */
  UFUNCTION(BlueprintCallable, Category = "UEVR Enhancements|Controller Actions")
  static bool GetBestHintForAction(const FS_VRControlContext &Context, const UInputAction *Action, EVRControllerHand PreferHand, FS_VRControlHint &OutHint);

  // ---- Mirroring ----

  /**
   * Left/right swapped equivalent of a button, for Left Hand Mode.
   * Touch: X<->A, Y<->B, grips, triggers. Frame: grips, triggers, shoulders; A/B/X/Y and D-pad never swap.
   * Stick clicks always swap (bMirrorSticks ignored for now). Start/Back never swap.
   * Swapping twice gives back the original button, so the same function maps physical->logical and logical->physical.
   */
  UFUNCTION(BlueprintPure, Category = "UEVR Enhancements|Controller Actions")
  static EVRInputButton MirrorInputButton(EVRInputButton InputButton, EVRControllerType ControllerType, bool bMirrorSticks);

  /** Left/right swapped stick, if bMirrorSticks. None stays None. */
  UFUNCTION(BlueprintPure, Category = "UEVR Enhancements|Controller Actions")
  static EVRControllerHand MirrorInputStick(EVRControllerHand InputStick, bool bMirrorSticks);

  /** Left <-> Right. None stays None. */
  UFUNCTION(BlueprintPure, Category = "UEVR Enhancements|Controller Actions")
  static EVRControllerHand OppositeHand(EVRControllerHand Hand);

  // ---- Control info ----

  UFUNCTION(BlueprintPure, Category = "UEVR Enhancements|Controller Actions")
  static bool GetControlInfo(FName ControlID, FS_VRControlInfo &ControlInfo);

  /** Controller actor a button is on: Right = VRControllerRight (dominant hand), Left = VRControllerLeft (off hand). None = unknown. Buttons only. */
  UFUNCTION(BlueprintPure, Category = "UEVR Enhancements|Controller Actions")
  static EVRControllerHand GetControlActorHand(const FS_VRControlContext &Context, FName ControlID);

  /** The physical hand a control is on for a controller type (None = not available on that type). */
  UFUNCTION(BlueprintPure, Category = "UEVR Enhancements|Controller Actions")
  static EVRControllerHand GetControlHand(const FS_VRControlInfo &Info, EVRControllerType ControllerType);

  // ---- Debug ----

  /** Logs DT_VRControllerMapping rows whose name doesn't end in "_<Control>", and controls missing from DT_VRControlInfo. */
  UFUNCTION(BlueprintCallable, Category = "UEVR Enhancements|Controller Actions")
  static void ValidateControlTables();

private:
  /** Loaded tables (loaded by path on first use). */
  static UDataTable *GetControllerMappingTable();
  static UDataTable *GetControlInfoTable();

  /** Enum name of a VR player state, e.g. "Build". */
  static FString GetStateName(EVRPlayerState State);

  /** Row name prefix for a state, e.g. Build -> "Build". PauseMenu -> "UIInteract". */
  static FString GetVRCurrentState(EVRPlayerState State);

  /** Finds the DT_VRControlInfo row for a physical button or stick. Returns nullptr if none. */
  static const FS_VRControlInfo *FindControlInfoByInput(EVRInputButton InputButton, EVRControllerHand InputStick, FName &OutControl);
};
