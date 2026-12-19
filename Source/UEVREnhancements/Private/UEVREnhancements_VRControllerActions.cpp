#include "UEVREnhancements_VRControllerActions.h"
#include "Engine/DataTable.h"
#include "InputAction.h"
#include "UEVREnhancements.h"

// Asset paths of the tables.
static const TCHAR *ControllerMappingTablePath = TEXT("/UEVREnhancements/Blueprints/Data/DT_VRControllerMapping.DT_VRControllerMapping");
static const TCHAR *ControlInfoTablePath = TEXT("/UEVREnhancements/Blueprints/Data/DT_VRControlInfo.DT_VRControlInfo");

// Frame-only controls that fall back to another control's row in the current state. Not used in Nudge state.
// Replaces BP: VRControllerActions._defaultButtonMap, used in GetControllerEvent ("Default Button Remap" comment).
static const TMap<FString, FString> DefaultButtonRemap = {
    {TEXT("DPadDown"), TEXT("LeftButtonX")},
    {TEXT("DPadUp"), TEXT("LeftButtonY")},
};


void UUEVREnhancements_VRControllerActions::DebugLog(FString DebugString) {
  UE_LOG(UEVREnhancements, Verbose, TEXT("[UEVRBridge] %s"), *DebugString);
}

// ---- Tables ----

/** DT_VRControllerMapping, loaded on first use and cached. */
UDataTable *UUEVREnhancements_VRControllerActions::GetControllerMappingTable() {
  static TWeakObjectPtr<UDataTable> Cached;
  if (!Cached.IsValid()) {
    Cached = LoadObject<UDataTable>(nullptr, ControllerMappingTablePath);
  }
  return Cached.Get();
}

/** DT_VRControlInfo, loaded on first use and cached. */
UDataTable *UUEVREnhancements_VRControllerActions::GetControlInfoTable() {
  static TWeakObjectPtr<UDataTable> Cached;
  if (!Cached.IsValid()) {
    Cached = LoadObject<UDataTable>(nullptr, ControlInfoTablePath);
  }
  return Cached.Get();
}

/** Enum name of a VR player state, e.g. "Build". */
FString UUEVREnhancements_VRControllerActions::GetStateName(EVRPlayerState State) {
  return StaticEnum<EVRPlayerState>()->GetNameStringByValue(static_cast<int64>(State));
}

/**
 * VR player state, used as part of controller state ID (the enum name, e.g. "Build"). PauseMenu -> "UIInteract".
 * Mirrors BP: VRControllerActions macro GetVRCurrentState (Enum to String + PauseMenu select).
 */
FString UUEVREnhancements_VRControllerActions::GetVRCurrentState(EVRPlayerState State) {
  // If pause menu, use UIInteract state instead
  if (State == EVRPlayerState::PauseMenu)
    return TEXT("UIInteract");
  return GetStateName(State);
}

// ---- Forward lookup ----

/**
 * Forward lookup: the DT_VRControllerMapping row a logical control resolves to in this context (first match wins).
 * Replaces BP: VRControllerActions.GetControllerEvent (the Make Array of row names + For Each Loop with Break).
 */
bool UUEVREnhancements_VRControllerActions::GetControllerEvent(const FS_VRControlContext &Context, const FString &Control, FS_VRControlEvent &OutEvent,
                                                               FName &OutRowName) {
  // Init output to default values
  OutEvent = FS_VRControlEvent();
  OutRowName = NAME_None;

  TArray<FString> Candidates;
  UDataTable *Table = GetControllerMappingTable();
  if (!Table) {
    return false;
  }

  if (!Context.EquipID.IsEmpty()) {
    // Note: (a "*" before an FString inside Printf is required: it passes the raw text)
    Candidates.Add(FString::Printf(TEXT("E%s_%s"), *Context.EquipID, *Control));
  }

  if (!Context.ZoneID.IsEmpty()) {
    Candidates.Add(FString::Printf(TEXT("Z%s_%s"), *Context.ZoneID, *Control));
  }

  FString CurrentState = GetVRCurrentState(Context.State);
  FString GameState = GetStateName(Context.GameState);
  Candidates.Add(FString::Printf(TEXT("%s_%s"), *CurrentState, *Control));
  if (!GameState.Equals(CurrentState)) {
    Candidates.Add(FString::Printf(TEXT("%s_%s"), *GameState, *Control));
  }
  if (Context.GameState != EVRPlayerState::Default) {
    Candidates.Add(FString::Printf(TEXT("Default_%s"), *Control));
  }
  if (const FString *Fallback = DefaultButtonRemap.Find(Control)) {
    // Default Frame button remaps for all states except Nudge
    if (Context.GameState != EVRPlayerState::Nudge)
      Candidates.Add(FString::Printf(TEXT("%s_%s"), *CurrentState, **Fallback));
  }

  for (const FString &Candidate : Candidates) {
    const FName RowName(*Candidate);
    if (const FS_VRControlEvent *Row = Table->FindRow<FS_VRControlEvent>(RowName, TEXT(""), false)) {
      OutEvent = *Row; // copy the row out
      OutRowName = RowName;
      return true;
    }
  }
  return false;
}

// ---- Mirroring ----

/**
 * Returns the left/right swapped equivalent of an input button depending on controller type (used for Left Hand Mode).
 * Replaces C++: UUEVREnhancements_UEVRBridge::MirrorInputButton (Touch-only mapping), used in InputActionsTick.
 */
EVRInputButton UUEVREnhancements_VRControllerActions::MirrorInputButton(EVRInputButton InputButton, EVRControllerType ControllerType, bool bMirrorSticks) {
  if (ControllerType == EVRControllerType::Frame) {
    // Steam Frame specific mirroring logic. DPad ignored (since it's Frame exclusive anyway)
    switch (InputButton) {
    case EVRInputButton::LeftX:
    case EVRInputButton::LeftY:
    case EVRInputButton::RightA:
    case EVRInputButton::RightB:
      return InputButton;
    default:
      break;
    }
  }
  switch (InputButton) {
  case EVRInputButton::LeftX:
    return EVRInputButton::RightA;
  case EVRInputButton::LeftY:
    return EVRInputButton::RightB;
  case EVRInputButton::RightA:
    return EVRInputButton::LeftX;
  case EVRInputButton::RightB:
    return EVRInputButton::LeftY;
  // Do we want to mirror Stick-clicks if bMirrorSticks is false? Currently always mirrored.
  // case EVRInputButton::LeftClick: return bMirrorSticks ? EVRInputButton::RightClick : InputButton;
  case EVRInputButton::LeftClick:
    return EVRInputButton::RightClick;
  case EVRInputButton::RightClick:
    return EVRInputButton::LeftClick;
  case EVRInputButton::LeftGrip:
    return EVRInputButton::RightGrip;
  case EVRInputButton::RightGrip:
    return EVRInputButton::LeftGrip;
  case EVRInputButton::LeftTrigger:
    return EVRInputButton::RightTrigger;
  case EVRInputButton::RightTrigger:
    return EVRInputButton::LeftTrigger;
  case EVRInputButton::LeftShoulder:
    return EVRInputButton::RightShoulder;
  case EVRInputButton::RightShoulder:
    return EVRInputButton::LeftShoulder;
  default:
    return InputButton; // Start, Back, D-pad
  }
}

/**
 * Left Hand Mode stick swap (only if bMirrorSticks).
 * Replaces C++: the stick Slot ternary in UUEVREnhancements_UEVRBridge::InputActionsTick.
 */
EVRControllerHand UUEVREnhancements_VRControllerActions::MirrorInputStick(EVRControllerHand InputStick, bool bMirrorSticks) {
  return bMirrorSticks ? OppositeHand(InputStick) : InputStick;
}

/** Left <-> Right; None stays None. */
EVRControllerHand UUEVREnhancements_VRControllerActions::OppositeHand(EVRControllerHand Hand) {
  switch (Hand) {
  case EVRControllerHand::Left:
    return EVRControllerHand::Right;
  case EVRControllerHand::Right:
    return EVRControllerHand::Left;
  default:
    return Hand;
  }
}

// ---- Control info ----

bool UUEVREnhancements_VRControllerActions::GetControlInfo(FName ControlID, FS_VRControlInfo &ControlInfo) {
  ControlInfo = FS_VRControlInfo();
  UDataTable *Table = GetControlInfoTable();
  if (!Table) return false;
  const FS_VRControlInfo *Info = Table->FindRow<FS_VRControlInfo>(ControlID, TEXT("GetControlInfo"), false);
  if (!Info) return false;
  ControlInfo = *Info;
  return true;
}

EVRControllerHand UUEVREnhancements_VRControllerActions::GetControlActorHand(const FS_VRControlContext &Context, FName ControlID) {
  FS_VRControlInfo Info;
  if (!GetControlInfo(ControlID, Info) || Info.InputStick != EVRControllerHand::None)
    return EVRControllerHand::None;

  if (!Context.bLeftHandMode)
    return GetControlHand(Info, Context.ControllerType);

  // Left-hand mode: find the physical button, then flip its hand because the controller actors are swapped
  FName PhysicalControl;
  const FS_VRControlInfo *Physical = FindControlInfoByInput(
      MirrorInputButton(Info.InputButton, Context.ControllerType, Context.bMirrorSticks), EVRControllerHand::None, PhysicalControl);
  return Physical ? OppositeHand(GetControlHand(*Physical, Context.ControllerType)) : EVRControllerHand::None;
}

/** Physical hand of a control for a controller type: FrameHand on Frame, otherwise TouchHand. None = not on this
 * controller. */
EVRControllerHand UUEVREnhancements_VRControllerActions::GetControlHand(const FS_VRControlInfo &Info, EVRControllerType ControllerType) {
  if (ControllerType == EVRControllerType::Frame) {
    return Info.FrameHand;
  }
  return Info.TouchHand;
}

/** DT_VRControlInfo row for a physical button (InputStick None) or stick. Used to turn a mirrored button back into a
 * control ID. */
const FS_VRControlInfo *UUEVREnhancements_VRControllerActions::FindControlInfoByInput(EVRInputButton InputButton, EVRControllerHand InputStick,
                                                                                      FName &OutControl) {
  UDataTable *Table = GetControlInfoTable();
  if (!Table) {
    return nullptr;
  }
  for (const TPair<FName, uint8 *> &Pair : Table->GetRowMap()) {
    const FS_VRControlInfo *Info = reinterpret_cast<const FS_VRControlInfo *>(Pair.Value);
    if (!Info || Info->InputStick != InputStick) {
      continue; // null, or a stick row on a button query (or the wrong stick)
    }
    if (InputStick == EVRControllerHand::None && Info->InputButton != InputButton) {
      continue; // button row, but a different button
    }
    OutControl = Pair.Key;
    return Info;
  }
  OutControl = NAME_None;
  return nullptr;
}

// ---- Reverse lookup (hints) ----

/**
 * Reverse lookup: every physical control that triggers Action, best first. Runs GetControllerEvent for each control,
 * so it always agrees with the real input path. Zone rows are ignored.
 * Replaces BP: the fixed hint textures in UI_WristMenuItem (ControlLeftImage, ControlRightImage and their LH/RH
 * variants, GetControlLeftImage/GetControlRightImage), and later the static icons in other hint widgets.
 */
TArray<FS_VRControlHint> UUEVREnhancements_VRControllerActions::FindHintsForAction(const FS_VRControlContext &Context, const UInputAction *Action) {
  TArray<FS_VRControlHint> Hints;
  UDataTable *InfoTable = GetControlInfoTable();
  UDataTable *MappingTable = GetControllerMappingTable();

  if (!InfoTable || !MappingTable || !Action) {
    return Hints;
  }

  // Copy Context to modify locally (ignore ZoneID for hints)
  FS_VRControlContext LocalContext = Context;
  LocalContext.ZoneID = "";

  // Loop through logical controls
  for (const TPair<FName, uint8 *> &Pair : InfoTable->GetRowMap()) {
    const FS_VRControlInfo *LogicalInfo = reinterpret_cast<const FS_VRControlInfo *>(Pair.Value);
    const FString ControlName = Pair.Key.ToString();
    FS_VRControlEvent Event;
    FName RowID;
    if (!GetControllerEvent(LocalContext, ControlName, Event, RowID)) {
      continue; // skip controls that don't generate an event
    }

    const bool bTapEvent = Event.InputAction.Get() == Action;
    const bool bHoldEvent = Event.InputHoldAction.Get() == Action;

    if (!bTapEvent && !bHoldEvent) {
      continue; // skip controls that don't trigger the action
    }

    const FS_VRControlInfo *PhysicalInfo = LogicalInfo;
    FName PhysicalControl = Pair.Key;

    if (Context.bLeftHandMode) {
      if (LogicalInfo->InputStick != EVRControllerHand::None)
        PhysicalInfo = FindControlInfoByInput(EVRInputButton::LeftX, MirrorInputStick(LogicalInfo->InputStick, Context.bMirrorSticks), PhysicalControl);
      else
        PhysicalInfo = FindControlInfoByInput(MirrorInputButton(LogicalInfo->InputButton, Context.ControllerType, Context.bMirrorSticks),
                                              EVRControllerHand::None, PhysicalControl);
      if (!PhysicalInfo)
        continue; // e.g. a control with no mirror row
    }

    // Check if the control is on a valid hand for this controller type (ie; don't show Frame-only hints for Touch)
    const EVRControllerHand Hand = GetControlHand(*PhysicalInfo, Context.ControllerType);
    if (Hand == EVRControllerHand::None) {
      continue;
    }

    auto AddHint = [&](bool bIsHold) {
      // Add default hint and get a reference to update it
      FS_VRControlHint &Hint = Hints.AddDefaulted_GetRef();
      Hint.Control = PhysicalControl.ToString();
      Hint.LogicalControl = ControlName;
      Hint.Hand = Hand;
      Hint.bHold = bIsHold;
      Hint.Icon = (bIsHold && PhysicalInfo->HoldIcon) ? PhysicalInfo->HoldIcon : PhysicalInfo->TapIcon;
      Hint.Priority = PhysicalInfo->Priority;
    };

    if (bTapEvent)
      AddHint(Event.HintAsHold);
    if (bHoldEvent)
      AddHint(true);
  }

  // Sort hints by priority and type (tap before hold)
  Hints.StableSort([](const FS_VRControlHint &A, const FS_VRControlHint &B) {
    if (A.Priority != B.Priority)
      return A.Priority > B.Priority; // higher priority first
    return !A.bHold && B.bHold;       // tap before hold
  });

  return Hints;
}

/**
 * The single hint to show for Action, preferring PreferHand if it has a match
 * (e.g. the hand acting as the mouse: VRControllerActions._lastActiveTrigger / UpdateActiveController).
 */
bool UUEVREnhancements_VRControllerActions::GetBestHintForAction(const FS_VRControlContext &Context, const UInputAction *Action, EVRControllerHand PreferHand,
                                                                 FS_VRControlHint &OutHint) {
  OutHint = FS_VRControlHint();

  TArray<FS_VRControlHint> Hints = FindHintsForAction(Context, Action);

  if (Hints.IsEmpty())
    return false;

  if (PreferHand != EVRControllerHand::None) {
    // Find the first hint that matches the preferred hand (if any).
    const FS_VRControlHint *Match = Hints.FindByPredicate([PreferHand](const FS_VRControlHint &Hint) { return Hint.Hand == PreferHand; });
    if (Match) {
      OutHint = *Match; // copy the element the pointer points at
      return true;
    }
  }
  OutHint = Hints[0];
  return true;
}

// ---- Debug ----

/** Logs table problems: mapping rows whose name doesn't end in "_<Control>", and controls missing from
 * DT_VRControlInfo. */
void UUEVREnhancements_VRControllerActions::ValidateControlTables() {
  // TODO (step 7)
}
