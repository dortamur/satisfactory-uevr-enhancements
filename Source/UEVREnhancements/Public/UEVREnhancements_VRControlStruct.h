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
