#include "EditorExtensions/PAPinControlTrack.h"
#include "Channels/MovieSceneChannelProxy.h"
#include "ControlRig.h"
#include "ControlRigSequencerEditorLibrary.h"
#include "LevelSequence.h"
#include "MovieScene.h"
#include "MovieSceneTimeHelpers.h"
#include "Sequencer/MovieSceneControlRigParameterSection.h"
#include "Sequencer/MovieSceneControlRigParameterTrack.h"
#include "ScopedTransaction.h"

namespace
{
	bool IsTransformControl(const ERigControlType ControlType)
	{
		return ControlType == ERigControlType::Transform || ControlType == ERigControlType::TransformNoScale
			|| ControlType == ERigControlType::EulerTransform;
	}

	bool GetPinChannels(UMovieSceneControlRigParameterSection* Section, const FName ControlName,
		const ERigControlType ControlType, FMovieSceneFloatChannel* OutChannels[6], int32 OutIndices[6])
	{
		if (!Section || !Section->GetControlNameMask(ControlName))
		{
			return false;
		}

		const bool bTransform = IsTransformControl(ControlType);
		const bool bPosition = ControlType == ERigControlType::Position;
		const bool bRotator = ControlType == ERigControlType::Rotator;
		if (!bTransform && !bPosition && !bRotator)
		{
			return false;
		}

		const FChannelMapInfo* Info = Section->ControlChannelMap.Find(ControlName);
		TArrayView<FMovieSceneFloatChannel*> Channels = Section->GetChannelProxy().GetChannels<FMovieSceneFloatChannel>();
		const int32 LastOffset = bTransform ? 5 : 2;
		if (!Info || Info->ChannelIndex < 0 || !Channels.IsValidIndex(Info->ChannelIndex + LastOffset))
		{
			return false;
		}

		for (int32 Component = 0; Component < 6; ++Component)
		{
			OutChannels[Component] = nullptr;
			OutIndices[Component] = INDEX_NONE;
			if ((Component < 3 && (bTransform || bPosition)) || (Component >= 3 && (bTransform || bRotator)))
			{
				const int32 ChannelOffset = bTransform ? Component : (bPosition ? Component : Component - 3);
				OutIndices[Component] = Info->ChannelIndex + ChannelOffset;
				OutChannels[Component] = Channels[OutIndices[Component]];
			}
		}
		return true;
	}

	bool GetPinScaleChannels(UMovieSceneControlRigParameterSection* Section, const FName ControlName,
		const ERigControlType ControlType, FMovieSceneFloatChannel* OutChannels[3], int32 OutIndices[3])
	{
		if (!Section || !Section->GetControlNameMask(ControlName) || !IsTransformControl(ControlType)
			|| ControlType == ERigControlType::TransformNoScale)
		{
			return false;
		}

		const FChannelMapInfo* Info = Section->ControlChannelMap.Find(ControlName);
		TArrayView<FMovieSceneFloatChannel*> Channels = Section->GetChannelProxy().GetChannels<FMovieSceneFloatChannel>();
		if (!Info || Info->ChannelIndex < 0 || !Channels.IsValidIndex(Info->ChannelIndex + 8))
		{
			return false;
		}

		for (int32 Component = 0; Component < 3; ++Component)
		{
			OutIndices[Component] = Info->ChannelIndex + 6 + Component;
			OutChannels[Component] = Channels[OutIndices[Component]];
		}
		return true;
	}

}

void UPAPinControlSection::RestorePin()
{
	if (!OriginalChannels.IsEmpty())
	{
		Modify();
	}

	for (const FPAPinControlChannelSnapshot& Snapshot : OriginalChannels)
	{
		if (!Snapshot.Section)
		{
			continue;
		}

		TArrayView<FMovieSceneFloatChannel*> Channels = Snapshot.Section->GetChannelProxy().GetChannels<FMovieSceneFloatChannel>();
		if (Channels.IsValidIndex(Snapshot.ChannelIndex) && Channels[Snapshot.ChannelIndex])
		{
			Snapshot.Section->Modify();
			*Channels[Snapshot.ChannelIndex] = Snapshot.OriginalChannel;
		}
	}
	OriginalChannels.Reset();
}

void UPAPinControlSection::RebuildPin()
{
	RestorePin();
	if (!IsActive() || !ControlRigTrack || ControlName.IsNone())
	{
		return;
	}

	UMovieScene* MovieScene = ControlRigTrack->GetTypedOuter<UMovieScene>();
	ULevelSequence* Sequence = MovieScene ? MovieScene->GetTypedOuter<ULevelSequence>() : nullptr;
	const ERigControlType RigControlType = static_cast<ERigControlType>(ControlType);
	if (!MovieScene || !Sequence || (!IsTransformControl(RigControlType) && RigControlType != ERigControlType::Position
		&& RigControlType != ERigControlType::Rotator))
	{
		return;
	}

	UControlRig* ControlRig = nullptr;
	for (const FControlRigSequencerBindingProxy& Binding : UControlRigSequencerEditorLibrary::GetControlRigs(Sequence))
	{
		if (Binding.Track == ControlRigTrack)
		{
			ControlRig = Binding.ControlRig;
			break;
		}
	}
	if (!ControlRig)
	{
		return;
	}

	const FFrameRate TickRate = MovieScene->GetTickResolution();
	const FFrameRate DisplayRate = MovieScene->GetDisplayRate();
	const TRange<FFrameNumber> PinRange = GetRange();
	if (!PinRange.HasLowerBound() || !PinRange.HasUpperBound() || PinRange.IsEmpty()
		|| TickRate.Numerator <= 0 || TickRate.Denominator <= 0 || DisplayRate.Numerator <= 0 || DisplayRate.Denominator <= 0)
	{
		return;
	}

	const int32 StartDisplayFrame = FFrameRate::TransformTime(
		FFrameTime(UE::MovieScene::DiscreteInclusiveLower(PinRange)), TickRate, DisplayRate).CeilToFrame().Value;
	const int32 EndDisplayFrame = FFrameRate::TransformTime(
		FFrameTime(UE::MovieScene::DiscreteExclusiveUpper(PinRange)), TickRate, DisplayRate).CeilToFrame().Value;
	if (EndDisplayFrame <= StartDisplayFrame)
	{
		return;
	}

	TArray<UMovieSceneControlRigParameterSection*> RigSections;
	for (UMovieSceneSection* BaseSection : ControlRigTrack->GetAllSections())
	{
		UMovieSceneControlRigParameterSection* RigSection = Cast<UMovieSceneControlRigParameterSection>(BaseSection);
		if (!RigSection || !RigSection->GetRange().Overlaps(PinRange))
		{
			continue;
		}

		FMovieSceneFloatChannel* Channels[6] = {nullptr, nullptr, nullptr, nullptr, nullptr, nullptr};
		int32 ChannelIndices[6] = {INDEX_NONE, INDEX_NONE, INDEX_NONE, INDEX_NONE, INDEX_NONE, INDEX_NONE};
		if (!GetPinChannels(RigSection, ControlName, RigControlType, Channels, ChannelIndices))
		{
			continue;
		}
		RigSections.Add(RigSection);
	}

	TArray<FFrameNumber> DisplayFrames;
	for (int32 DisplayFrame = StartDisplayFrame; DisplayFrame < EndDisplayFrame; ++DisplayFrame)
	{
		const FFrameNumber TickFrame = FFrameRate::TransformTime(
			FFrameTime(FFrameNumber(DisplayFrame)), DisplayRate, TickRate).RoundToFrame();
		for (const UMovieSceneControlRigParameterSection* RigSection : RigSections)
		{
			if (RigSection->GetRange().Contains(TickFrame))
			{
				DisplayFrames.Add(FFrameNumber(DisplayFrame));
				break;
			}
		}
	}
	if (DisplayFrames.IsEmpty())
	{
		return;
	}

	TArray<FTransform> WorldTransforms = UControlRigSequencerEditorLibrary::GetControlRigWorldTransforms(
		Sequence, ControlRig, ControlName, DisplayFrames);
	if (WorldTransforms.Num() != DisplayFrames.Num())
	{
		return;
	}

	Modify();
	TArray<FPAPinControlChannelSnapshot> ScaleSnapshots;
	for (UMovieSceneControlRigParameterSection* RigSection : RigSections)
	{
		FMovieSceneFloatChannel* Channels[6] = {nullptr, nullptr, nullptr, nullptr, nullptr, nullptr};
		int32 ChannelIndices[6] = {INDEX_NONE, INDEX_NONE, INDEX_NONE, INDEX_NONE, INDEX_NONE, INDEX_NONE};
		if (!GetPinChannels(RigSection, ControlName, RigControlType, Channels, ChannelIndices))
		{
			continue;
		}

		for (int32 Component = 0; Component < 6; ++Component)
		{
			if (!Channels[Component])
			{
				continue;
			}

			FPAPinControlChannelSnapshot& Snapshot = OriginalChannels.AddDefaulted_GetRef();
			Snapshot.Section = RigSection;
			Snapshot.ChannelIndex = ChannelIndices[Component];
			Snapshot.OriginalChannel = *Channels[Component];
		}

		FMovieSceneFloatChannel* ScaleChannels[3] = {nullptr, nullptr, nullptr};
		int32 ScaleChannelIndices[3] = {INDEX_NONE, INDEX_NONE, INDEX_NONE};
		if (GetPinScaleChannels(RigSection, ControlName, RigControlType, ScaleChannels, ScaleChannelIndices))
		{
			RigSection->Modify();
			for (int32 Component = 0; Component < 3; ++Component)
			{
				FPAPinControlChannelSnapshot& Snapshot = ScaleSnapshots.AddDefaulted_GetRef();
				Snapshot.Section = RigSection;
				Snapshot.ChannelIndex = ScaleChannelIndices[Component];
				Snapshot.OriginalChannel = *ScaleChannels[Component];
			}
		}
	}

	for (FTransform& WorldTransform : WorldTransforms)
	{
		FVector Translation = WorldTransform.GetTranslation();
		if (bTranslateX) Translation.X = PinnedTranslation.X;
		if (bTranslateY) Translation.Y = PinnedTranslation.Y;
		if (bTranslateZ) Translation.Z = PinnedTranslation.Z;
		WorldTransform.SetTranslation(Translation);

		FRotator Rotation = WorldTransform.Rotator();
		if (bPitch) Rotation.Pitch = PinnedRotation.Pitch;
		if (bYaw) Rotation.Yaw = PinnedRotation.Yaw;
		if (bRoll) Rotation.Roll = PinnedRotation.Roll;
		WorldTransform.SetRotation(Rotation.Quaternion());
	}
	UControlRigSequencerEditorLibrary::SetControlRigWorldTransforms(Sequence, ControlRig, ControlName,
		DisplayFrames, WorldTransforms);
	for (const FPAPinControlChannelSnapshot& Snapshot : ScaleSnapshots)
	{
		if (!Snapshot.Section)
		{
			continue;
		}

		TArrayView<FMovieSceneFloatChannel*> Channels = Snapshot.Section->GetChannelProxy().GetChannels<FMovieSceneFloatChannel>();
		if (Channels.IsValidIndex(Snapshot.ChannelIndex) && Channels[Snapshot.ChannelIndex])
		{
			*Channels[Snapshot.ChannelIndex] = Snapshot.OriginalChannel;
		}
	}
}

void UPAPinControlSection::SetAttributes(const bool bNewTranslateX, const bool bNewTranslateY,
	const bool bNewTranslateZ, const bool bNewPitch, const bool bNewYaw, const bool bNewRoll)
{
	if (bTranslateX == bNewTranslateX && bTranslateY == bNewTranslateY && bTranslateZ == bNewTranslateZ
		&& bPitch == bNewPitch && bYaw == bNewYaw && bRoll == bNewRoll)
	{
		return;
	}

	const FScopedTransaction Transaction(NSLOCTEXT("PAPinControl", "SetPinAttributes", "Set Pin Control Attributes"));
	Modify();
	bTranslateX = bNewTranslateX;
	bTranslateY = bNewTranslateY;
	bTranslateZ = bNewTranslateZ;
	bPitch = bNewPitch;
	bYaw = bNewYaw;
	bRoll = bNewRoll;
	RebuildPin();
}

#if WITH_EDITOR
void UPAPinControlSection::PostEditChangeProperty(FPropertyChangedEvent& PropertyChangedEvent)
{
	Super::PostEditChangeProperty(PropertyChangedEvent);
	RebuildPin();
}
#endif

bool UPAPinControlSection::IsRangeAvailable(const TRange<FFrameNumber>& ProposedRange) const
{
	const UPAPinControlTrack* PinTrack = GetTypedOuter<UPAPinControlTrack>();
	if (!PinTrack)
	{
		return true;
	}

	for (UMovieSceneSection* Existing : PinTrack->GetAllSections())
	{
		const UPAPinControlSection* ExistingPin = Cast<UPAPinControlSection>(Existing);
		if (ExistingPin && ExistingPin != this && ExistingPin->ControlName == ControlName
			&& ExistingPin->ControlRigTrack == ControlRigTrack
			&& ExistingPin->GetRange().Overlaps(ProposedRange))
		{
			return false;
		}
	}
	return true;
}

FString UPAPinControlSection::GetPinnedAttributeNames() const
{
	TArray<FString> Names;
	if (bTranslateX) Names.Add(TEXT("Translate.X"));
	if (bTranslateY) Names.Add(TEXT("Translate.Y"));
	if (bTranslateZ) Names.Add(TEXT("Translate.Z"));
	if (bPitch) Names.Add(TEXT("Rotation.Pitch"));
	if (bYaw) Names.Add(TEXT("Rotation.Yaw"));
	if (bRoll) Names.Add(TEXT("Rotation.Roll"));
	return Names.IsEmpty() ? TEXT("None") : FString::Join(Names, TEXT(", "));
}

TSubclassOf<UMovieSceneSection> UPAPinControlTrack::GetSectionClass() const
{
	return UPAPinControlSection::StaticClass();
}

void UPAPinControlTrack::RemoveSection(UMovieSceneSection& Section)
{
	if (UPAPinControlSection* PinSection = Cast<UPAPinControlSection>(&Section))
	{
		PinSection->RestorePin();
	}
	Super::RemoveSection(Section);
}

void UPAPinControlTrack::RemoveSectionAt(const int32 SectionIndex)
{
	const TArray<UMovieSceneSection*>& AllSections = GetAllSections();
	if (AllSections.IsValidIndex(SectionIndex))
	{
		if (UPAPinControlSection* PinSection = Cast<UPAPinControlSection>(AllSections[SectionIndex]))
		{
			PinSection->RestorePin();
		}
	}
	Super::RemoveSectionAt(SectionIndex);
}

void UPAPinControlTrack::RemoveAllAnimationData()
{
	for (UMovieSceneSection* Section : GetAllSections())
	{
		if (UPAPinControlSection* PinSection = Cast<UPAPinControlSection>(Section))
		{
			PinSection->RestorePin();
		}
	}
	Super::RemoveAllAnimationData();
}