#pragma once

#include "Channels/MovieSceneFloatChannel.h"
#include "EditorExtensions/PASequencerTrack.h"
#include "PAPinControlTrack.generated.h"

class UMovieSceneControlRigParameterSection;
class UMovieSceneControlRigParameterTrack;
struct FPropertyChangedEvent;

USTRUCT()
struct FPAPinControlChannelSnapshot
{
	GENERATED_BODY()

	UPROPERTY()
	TObjectPtr<UMovieSceneControlRigParameterSection> Section;

	UPROPERTY()
	int32 ChannelIndex = INDEX_NONE;

	UPROPERTY()
	FMovieSceneFloatChannel OriginalChannel;
};

UCLASS()
class PROCANIM_API UPAPinControlSection : public UPASequencerSection
{
	GENERATED_BODY()

public:
#if WITH_EDITOR
	virtual void PostEditChangeProperty(FPropertyChangedEvent& PropertyChangedEvent) override;
#endif

	UPROPERTY()
	FName ControlName;

	UPROPERTY()
	int32 ControlType = INDEX_NONE;

	UPROPERTY()
	TObjectPtr<UMovieSceneControlRigParameterTrack> ControlRigTrack;

	UPROPERTY()
	FVector PinnedTranslation = FVector::ZeroVector;

	UPROPERTY()
	FRotator PinnedRotation = FRotator::ZeroRotator;

	UPROPERTY()
	bool bTranslateX = false;

	UPROPERTY()
	bool bTranslateY = false;

	UPROPERTY()
	bool bTranslateZ = false;

	UPROPERTY()
	bool bPitch = false;

	UPROPERTY()
	bool bYaw = false;

	UPROPERTY()
	bool bRoll = false;

	UPROPERTY()
	TArray<FPAPinControlChannelSnapshot> OriginalChannels;

	void RestorePin();
	void RebuildPin();
	void SetAttributes(bool bNewTranslateX, bool bNewTranslateY, bool bNewTranslateZ,
		bool bNewPitch, bool bNewYaw, bool bNewRoll);
	bool IsRangeAvailable(const TRange<FFrameNumber>& ProposedRange) const;
	FString GetPinnedAttributeNames() const;
};

UCLASS()
class PROCANIM_API UPAPinControlTrack : public UPASequencerTrack
{
	GENERATED_BODY()

public:
	virtual TSubclassOf<UMovieSceneSection> GetSectionClass() const override;
	virtual void RemoveSection(UMovieSceneSection& Section) override;
	virtual void RemoveSectionAt(int32 SectionIndex) override;
	virtual void RemoveAllAnimationData() override;
};