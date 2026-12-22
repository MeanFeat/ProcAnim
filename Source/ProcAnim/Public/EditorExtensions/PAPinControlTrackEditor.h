#pragma once

#include "ISequencerSection.h"
#include "MovieSceneTrackEditor.h"

class UPAPinControlSection;
class UPAPinControlTrack;

class FPAPinControlSectionInterface : public FSequencerSection
{
public:
	FPAPinControlSectionInterface(UPAPinControlSection& InSection, const TSharedPtr<ISequencer>& InSequencer);

	virtual void BuildSectionContextMenu(FMenuBuilder& MenuBuilder, const FGuid& ObjectBinding) override;
	virtual FText GetSectionTitle() const override;
	virtual FText GetSectionToolTip() const override;
	virtual void Tick(const FGeometry& AllottedGeometry, const FGeometry& ClippedGeometry,
		double CurrentTime, float DeltaTime) override;
	virtual void ResizeSection(ESequencerSectionResizeMode ResizeMode, FFrameNumber ResizeFrameNumber) override;
	virtual void SlipSection(FFrameNumber SlipTime) override;
	virtual void DilateSection(const TRange<FFrameNumber>& NewRange, float DilationFactor) override;

private:
	void RebuildAfterRangeChange(const TRange<FFrameNumber>& PreviousRange);
	void RefreshSequencer();
	UPAPinControlSection& PinSection;
	TWeakPtr<ISequencer> Sequencer;
	TRange<FFrameNumber> LastRange;
	TRange<FFrameNumber> PendingRange;
	bool bLastActive = true;
	bool bHasPendingRangeChange = false;
};

class FPAPinControlTrackEditor : public FMovieSceneTrackEditor
{
public:
	explicit FPAPinControlTrackEditor(TSharedRef<ISequencer> InSequencer);

	virtual bool SupportsType(TSubclassOf<UMovieSceneTrack> TrackClass) const override;
	virtual void BuildAddTrackMenu(FMenuBuilder& MenuBuilder) override;
	virtual TSharedPtr<SWidget> BuildOutlinerEditWidget(const FGuid& ObjectBinding, UMovieSceneTrack* Track,
		const FBuildEditWidgetParams& Params) override;
	virtual TSharedRef<ISequencerSection> MakeSectionInterface(
		UMovieSceneSection& SectionObject, UMovieSceneTrack& Track, FGuid ObjectBinding) override;

private:
	void AddPinControlTrack();
	void AddPinControlSection(const FGuid& ObjectBinding, UPAPinControlTrack* PinTrack,
		bool bPinTranslation, bool bPinRotation, int32 TrackInsertRowIndex);
	bool CanAddPinControlTrack() const;
	bool CanAddPinControlSection(const FGuid& ObjectBinding, const UPAPinControlTrack* PinTrack) const;
};