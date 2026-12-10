#pragma once
#include "CoreMinimal.h"
#include "Engine/DataTable.h"
#include "UEVREnhancements_Enumerators.h"
#include "UEVREnhancements_VRControlStruct.generated.h"

class UInputAction;
class UTexture2D;

/**
 * DT_VRControllerMapping row: what a control does in a given state.
 * Row name = "<Prefix>_<Control>", where Prefix is a state (e.g. Build), E<EquipID> or Z<ZoneID>.
 */
USTRUCT(BlueprintType)
struct FS_VRControlEvent : public FTableRowBase
{
	GENERATED_BODY()
public:
	UPROPERTY(BlueprintReadWrite, EditAnywhere)
	EVRPlayerState State = EVRPlayerState::Default;

	/** Logical control ID, e.g. RightButtonA. Must match the row name suffix. */
	UPROPERTY(BlueprintReadWrite, EditAnywhere)
	FString Control;

	/** Action triggered on press (tap). */
	UPROPERTY(BlueprintReadWrite, EditAnywhere)
	TObjectPtr<UInputAction> InputAction = nullptr;

	/** Action triggered when held. */
	UPROPERTY(BlueprintReadWrite, EditAnywhere)
	TObjectPtr<UInputAction> InputHoldAction = nullptr;

	UPROPERTY(BlueprintReadWrite, EditAnywhere)
	bool Ongoing = false;

	UPROPERTY(BlueprintReadWrite, EditAnywhere)
	bool Completed = false;

	UPROPERTY(BlueprintReadWrite, EditAnywhere)
	bool HintAsHold = false;

	/** Action icon shown in button hints for this control. */
	UPROPERTY(BlueprintReadWrite, EditAnywhere)
	TObjectPtr<UTexture2D> HintIcon = nullptr;
};

/**
 * DT_VRControlInfo row: describes a physical control per controller type.
 * Row name = logical control ID, e.g. RightButtonA.
 */
USTRUCT(BlueprintType)
struct FS_VRControlInfo : public FTableRowBase
{
	GENERATED_BODY()
public:
	/** Bridge button for this control. Ignored if InputStick is set. */
	UPROPERTY(BlueprintReadWrite, EditAnywhere)
	EVRInputButton InputButton = EVRInputButton::LeftX;

	/** Stick for stick-axis controls (e.g. RightStickXY). None = this control is a button. */
	UPROPERTY(BlueprintReadWrite, EditAnywhere)
	EVRControllerHand InputStick = EVRControllerHand::None;

	UPROPERTY(BlueprintReadWrite, EditAnywhere)
	TObjectPtr<UTexture2D> TapIcon = nullptr;

	/** Optional; falls back to TapIcon. */
	UPROPERTY(BlueprintReadWrite, EditAnywhere)
	TObjectPtr<UTexture2D> HoldIcon = nullptr;

	/** Physical hand on Touch controllers. None = not available on Touch. */
	UPROPERTY(BlueprintReadWrite, EditAnywhere)
	EVRControllerHand TouchHand = EVRControllerHand::None;

	/** Physical hand on Frame controllers. None = not available on Frame. */
	UPROPERTY(BlueprintReadWrite, EditAnywhere)
	EVRControllerHand FrameHand = EVRControllerHand::None;

	/** Higher wins when several controls trigger the same action. */
	UPROPERTY(BlueprintReadWrite, EditAnywhere)
	int32 Priority = 0;
};

/**
 * Everything that decides which DT_VRControllerMapping row a control resolves to,
 * plus the settings that decide which physical button that is.
 * Built by Blueprint (VRControllerActions) and passed into the UUEVREnhancements_VRControllerActions functions.
 */
USTRUCT(BlueprintType)
struct FS_VRControlContext
{
	GENERATED_BODY()
public:
	/** VRCurrentState (PauseMenu is treated as UIInteract, as in GetVRCurrentState). */
	UPROPERTY(BlueprintReadWrite, EditAnywhere)
	EVRPlayerState State = EVRPlayerState::Default;

	/** VRCurrentGameState (the underlying game state, e.g. Build while a UI is open). */
	UPROPERTY(BlueprintReadWrite, EditAnywhere)
	EVRPlayerState GameState = EVRPlayerState::Default;

	/** Equipped item ID for "E<EquipID>_" rows. Empty = none. */
	UPROPERTY(BlueprintReadWrite, EditAnywhere)
	FString EquipID;

	/** Interaction zone ID for "Z<ZoneID>_" rows. Empty = none. Ignored by hint lookups. */
	UPROPERTY(BlueprintReadWrite, EditAnywhere)
	FString ZoneID;

	UPROPERTY(BlueprintReadWrite, EditAnywhere)
	EVRControllerType ControllerType = EVRControllerType::Touch;

	UPROPERTY(BlueprintReadWrite, EditAnywhere)
	bool bLeftHandMode = false;

	/** In Left Hand Mode, also swap the sticks (and stick clicks). */
	UPROPERTY(BlueprintReadWrite, EditAnywhere)
	bool bMirrorSticks = true;
};

/** One way to trigger an action: which physical control, on which hand, and the icon to show. */
USTRUCT(BlueprintType)
struct FS_VRControlHint
{
	GENERATED_BODY()
public:
	/** Physical control ID (after Left Hand Mode mirroring), e.g. RightButtonA. */
	UPROPERTY(BlueprintReadWrite, EditAnywhere)
	FString Control;

	/** Logical control ID as used in DT_VRControllerMapping row names. */
	UPROPERTY(BlueprintReadWrite, EditAnywhere)
	FString LogicalControl;

	/** Physical hand the control is on. */
	UPROPERTY(BlueprintReadWrite, EditAnywhere)
	EVRControllerHand Hand = EVRControllerHand::None;

	/** True if the action is the control's hold action rather than its tap action. */
	UPROPERTY(BlueprintReadWrite, EditAnywhere)
	bool bHold = false;

	/** HoldIcon if bHold (falling back to TapIcon), otherwise TapIcon. */
	UPROPERTY(BlueprintReadWrite, EditAnywhere)
	TObjectPtr<UTexture2D> Icon = nullptr;

	UPROPERTY(BlueprintReadWrite, EditAnywhere)
	int32 Priority = 0;
};
