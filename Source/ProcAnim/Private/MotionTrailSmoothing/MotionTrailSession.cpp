#include "MotionTrailSession.h"
#include "MotionTrailLayerData.h"
#include "ControlRig.h"
#include "Constraints/ControlRigTransformableHandle.h"
#include "ConstraintsManager.h"
#include "ControlRigSequencerEditorLibrary.h"
#include "Channels/MovieSceneChannelProxy.h"
#include "Channels/MovieSceneFloatChannel.h"
#include "Editor.h"
#include "Editor/Transactor.h"
#include "ISequencer.h"
#include "LevelSequence.h"
#include "LevelSequenceEditorBlueprintLibrary.h"
#include "MovieScene.h"
#include "MovieSceneBinding.h"
#include "MovieSceneSection.h"
#include "MovieSceneTrack.h"
#include "MovieSceneTimeHelpers.h"
#include "Rigs/RigHierarchy.h"
#include "ScopedTransaction.h"
#include "Animation/MovieScene2DTransformSection.h"
#include "Serialization/MemoryWriter.h"
#include "Serialization/ObjectAndNameAsStringProxyArchive.h"
#include "Sequencer/MovieSceneControlRigParameterSection.h"
#include "Sequencer/MovieSceneControlRigParameterTrack.h"
#include "Tools/EvaluateSequencerTools.h"
#include "UObject/UnrealType.h"
#include "ProfilingDebugging/CpuProfilerTrace.h"
#include "ProfilingDebugging/CountersTrace.h"

#define LOCTEXT_NAMESPACE "MotionTrailSmoothingSession"

TRACE_DECLARE_INT_COUNTER(MotionTrailSampleCount, TEXT("Motion Trail Brush/Samples"));
TRACE_DECLARE_INT_COUNTER(MotionTrailChangedCount, TEXT("Motion Trail Brush/Changed Samples"));
TRACE_DECLARE_INT_COUNTER(MotionTrailWriteCount, TEXT("Motion Trail Brush/Keys Per Channel"));

namespace MotionTrailSmoothing
{
	namespace
	{
		struct FFloatChannelKeyBatch
		{
			int32 Component = INDEX_NONE;
			TArray<FFrameNumber> Times;
			TArray<FMovieSceneFloatValue> Values;
			bool bChanged = false;
		};

		bool GetControlFloatChannels(UMovieSceneControlRigParameterSection* Section, const FName ControlName,
			const ERigControlType ControlType, const bool bWriteTranslation, const bool bWriteRotation,
			FMovieSceneFloatChannel* OutTranslation[3], FMovieSceneFloatChannel* OutRotation[3])
		{
			if (!Section || !Section->GetControlNameMask(ControlName))
			{
				return false;
			}

			const bool bVector = ControlType == ERigControlType::Position || ControlType == ERigControlType::Rotator;
			const bool bTransform = ControlType == ERigControlType::Transform || ControlType == ERigControlType::TransformNoScale
				|| ControlType == ERigControlType::EulerTransform;
			if (!bVector && !bTransform)
			{
				return false;
			}

			const TArrayView<FMovieSceneFloatChannel*> Channels = Section->GetChannelProxy().GetChannels<FMovieSceneFloatChannel>();
			const FChannelMapInfo* Info = Section->ControlChannelMap.Find(ControlName);
			if (!Info || Info->ChannelIndex < 0 || !Channels.IsValidIndex(Info->ChannelIndex + (bTransform ? 5 : 2)))
			{
				return false;
			}
			for (int32 Axis = 0; Axis < 3; ++Axis)
			{
				if (bWriteTranslation && (bTransform || ControlType == ERigControlType::Position))
				{
					OutTranslation[Axis] = Channels[Info->ChannelIndex + Axis];
				}
				if (bWriteRotation && (bTransform || ControlType == ERigControlType::Rotator))
				{
					OutRotation[Axis] = Channels[Info->ChannelIndex + (bTransform ? 3 : 0) + Axis];
				}
			}
			return true;
		}

		bool BuildControlKeyBatches(UMovieSceneControlRigParameterSection* Section, const FName ControlName,
			ERigControlType ControlType, ERigControlAxis PrimaryAxis, const TArray<FFrameNumber>& SourceFrames,
			const FFrameRate& DisplayRate, const FFrameRate& TickRate, const TArray<FTransform>& CurrentWorld,
			const TArray<FRigControlValue>& CurrentValues, const TArray<FTransform>& CurrentGlobal,
			const TArray<FFrameNumber>& KeyFrames, const TArray<FTransform>& TargetWorld,
			bool bWriteTranslation, bool bWriteRotation, TArray<FFloatChannelKeyBatch>& OutBatches)
		{
			if (!Section || (!bWriteTranslation && !bWriteRotation) || KeyFrames.IsEmpty() || KeyFrames.Num() != TargetWorld.Num()
				|| SourceFrames.Num() != CurrentWorld.Num() || SourceFrames.Num() != CurrentValues.Num()
				|| SourceFrames.Num() != CurrentGlobal.Num())
			{
				return false;
			}

			FMovieSceneFloatChannel* TranslationChannels[3] = {nullptr, nullptr, nullptr};
			FMovieSceneFloatChannel* RotationChannels[3] = {nullptr, nullptr, nullptr};
			if (!GetControlFloatChannels(Section, ControlName, ControlType, bWriteTranslation, bWriteRotation,
				TranslationChannels, RotationChannels))
			{
				return false;
			}

			FMovieSceneFloatChannel* Channels[6] = {
				TranslationChannels[0], TranslationChannels[1], TranslationChannels[2],
				RotationChannels[0], RotationChannels[1], RotationChannels[2]};
			int32 BatchIndices[6] = {INDEX_NONE, INDEX_NONE, INDEX_NONE, INDEX_NONE, INDEX_NONE, INDEX_NONE};
			for (int32 Component = 0; Component < 6; ++Component)
			{
				if ((Component < 3 && bWriteTranslation) || (Component >= 3 && bWriteRotation))
				{
					if (!Channels[Component])
					{
						return false;
					}
					BatchIndices[Component] = OutBatches.Num();
					FFloatChannelKeyBatch& Batch = OutBatches.AddDefaulted_GetRef();
					Batch.Component = Component;
					Batch.Times.Reserve(KeyFrames.Num());
					Batch.Values.Reserve(KeyFrames.Num());
				}
			}

			const auto HasZeroScale = [](const FTransform& Transform)
			{
				const FVector Scale = Transform.GetScale3D();
				return FMath::IsNearlyZero(Scale.X) || FMath::IsNearlyZero(Scale.Y) || FMath::IsNearlyZero(Scale.Z);
			};
			int32 SourceIndex = 0;
			FFrameNumber PreviousTickFrame;
			for (int32 Index = 0; Index < KeyFrames.Num(); ++Index)
			{
				while (SourceFrames.IsValidIndex(SourceIndex) && SourceFrames[SourceIndex] < KeyFrames[Index])
				{
					++SourceIndex;
				}
				if (!SourceFrames.IsValidIndex(SourceIndex) || SourceFrames[SourceIndex] != KeyFrames[Index]
					|| CurrentWorld[SourceIndex].ContainsNaN() || CurrentGlobal[SourceIndex].ContainsNaN()
					|| TargetWorld[Index].ContainsNaN())
				{
					return false;
				}

				const FTransform CurrentLocal = CurrentValues[SourceIndex].GetAsTransform(ControlType, PrimaryAxis);
				if (CurrentLocal.ContainsNaN() || HasZeroScale(CurrentLocal) || HasZeroScale(CurrentGlobal[SourceIndex]))
				{
					return false;
				}
				const FTransform RigToWorld = CurrentGlobal[SourceIndex].GetRelativeTransformReverse(CurrentWorld[SourceIndex]);
				const FTransform TargetGlobal = TargetWorld[Index].GetRelativeTransform(RigToWorld);
				const FTransform ControlToRig = CurrentLocal.GetRelativeTransformReverse(CurrentGlobal[SourceIndex]);
				const FTransform TargetLocal = TargetGlobal.GetRelativeTransform(ControlToRig);
				if (RigToWorld.ContainsNaN() || ControlToRig.ContainsNaN() || TargetLocal.ContainsNaN()
					|| HasZeroScale(RigToWorld) || HasZeroScale(ControlToRig))
				{
					return false;
				}

				const FFrameNumber TickFrame = FFrameRate::TransformTime(FFrameTime(KeyFrames[Index]), DisplayRate, TickRate).RoundToFrame();
				if (Index > 0 && TickFrame <= PreviousTickFrame)
				{
					return false;
				}
				PreviousTickFrame = TickFrame;
				float SectionWeight = 1.0f;
				if (!Section->Weight.Evaluate(FFrameTime(TickFrame), SectionWeight))
				{
					const TOptional<float> DefaultWeight = Section->Weight.GetDefault();
					if (DefaultWeight.IsSet())
					{
						SectionWeight = DefaultWeight.GetValue();
					}
				}
				if (!FMath::IsFinite(SectionWeight) || FMath::IsNearlyZero(SectionWeight))
				{
					return false;
				}
				const FVector TranslationDelta = TargetLocal.GetTranslation() - CurrentLocal.GetTranslation();
				const FRotator CurrentRotation = CurrentLocal.Rotator();
				const FRotator TargetRotation = TargetLocal.Rotator();
				const double TransformRotationDelta[3] = {
					FMath::FindDeltaAngleDegrees(CurrentRotation.Roll, TargetRotation.Roll),
					FMath::FindDeltaAngleDegrees(CurrentRotation.Pitch, TargetRotation.Pitch),
					FMath::FindDeltaAngleDegrees(CurrentRotation.Yaw, TargetRotation.Yaw)};
				const double RotatorDelta[3] = {TransformRotationDelta[1], TransformRotationDelta[2], TransformRotationDelta[0]};
				for (int32 Component = 0; Component < 6; ++Component)
				{
					if (BatchIndices[Component] == INDEX_NONE)
					{
						continue;
					}
					FFloatChannelKeyBatch& Batch = OutBatches[BatchIndices[Component]];
					FMovieSceneFloatChannel* Channel = Channels[Component];
					float ExistingCurveValue = 0.0f;
					if (!Channel->Evaluate(FFrameTime(TickFrame), ExistingCurveValue))
					{
						const TOptional<float> DefaultValue = Channel->GetDefault();
						if (DefaultValue.IsSet())
						{
							ExistingCurveValue = DefaultValue.GetValue();
						}
					}

					const double Delta = Component < 3 ? TranslationDelta[Component]
						: (ControlType == ERigControlType::Rotator ? RotatorDelta[Component - 3] : TransformRotationDelta[Component - 3]);
					const float KeyValue = static_cast<float>(ExistingCurveValue + Delta / SectionWeight);
					if (!FMath::IsFinite(KeyValue))
					{
						return false;
					}
					Batch.Times.Add(TickFrame);
					Batch.Values.Emplace(KeyValue);
					Batch.bChanged |= !FMath::IsNearlyZero(Delta, 1.e-6);
				}
			}
			OutBatches.RemoveAll([](const FFloatChannelKeyBatch& Batch) { return !Batch.bChanged; });
			return true;
		}

		bool ApplyControlKeyBatches(UMovieSceneControlRigParameterSection* Section, FName ControlName,
			ERigControlType ControlType, TArray<FFloatChannelKeyBatch>& Batches)
		{
			if (Batches.IsEmpty())
			{
				return true;
			}
			FMovieSceneFloatChannel* TranslationChannels[3] = {nullptr, nullptr, nullptr};
			FMovieSceneFloatChannel* RotationChannels[3] = {nullptr, nullptr, nullptr};
			if (!GetControlFloatChannels(Section, ControlName, ControlType, true, true, TranslationChannels, RotationChannels))
			{
				return false;
			}
			FMovieSceneFloatChannel* Channels[6] = {
				TranslationChannels[0], TranslationChannels[1], TranslationChannels[2],
				RotationChannels[0], RotationChannels[1], RotationChannels[2]};
			for (const FFloatChannelKeyBatch& Batch : Batches)
			{
				if (Batch.Component < 0 || Batch.Component >= 6 || !Channels[Batch.Component])
				{
					return false;
				}
			}
			for (FFloatChannelKeyBatch& Batch : Batches)
			{
				Channels[Batch.Component]->UpdateOrAddKeys(Batch.Times, Batch.Values);
			}
			return true;
		}

		struct FSectionCurves
		{
			TWeakObjectPtr<UMovieSceneSection> Section;
			TArray<uint8> Bytes;
		};

		bool SnapshotChannels(UMovieSceneSection* Section, TArray<uint8>& Bytes)
		{
			Bytes.Reset();
			FMemoryWriter Writer(Bytes);
			FObjectAndNameAsStringProxyArchive Archive(Writer, false);
			for (const FMovieSceneChannelEntry& Entry : Section->GetChannelProxy().GetAllEntries())
			{
				const FString TypeName = Entry.GetChannelTypeName().ToString();
				UScriptStruct* Type = FindFirstObjectSafe<UScriptStruct>(TypeName);
				if (!Type || !Type->IsChildOf(FMovieSceneChannel::StaticStruct()))
				{
					return false;
				}
				FString StoredTypeName = TypeName;
				Archive << StoredTypeName;
				int32 Count = Entry.GetChannels().Num();
				Archive << Count;
				for (FMovieSceneChannel* Channel : Entry.GetChannels())
				{
					if (!Channel)
					{
						return false;
					}
					Type->SerializeItem(Archive, Channel, nullptr);
				}
			}
			return !Archive.IsError();
		}

		bool SnapshotScene(UMovieScene* MovieScene, const UMovieSceneSection* MutableSection, TArray<FSectionCurves>& OutCurves)
		{
			TRACE_CPUPROFILER_EVENT_SCOPE(MotionTrail_SnapshotSource);
			TSet<UMovieSceneTrack*> Tracks;
			for (UMovieSceneTrack* Track : MovieScene->GetTracks())
			{
				Tracks.Add(Track);
			}
			for (const FMovieSceneBinding& Binding : static_cast<const UMovieScene*>(MovieScene)->GetBindings())
			{
				for (UMovieSceneTrack* Track : Binding.GetTracks())
				{
					Tracks.Add(Track);
				}
			}
			for (UMovieSceneTrack* Track : Tracks)
			{
				if (!Track)
				{
					return false;
				}
				for (UMovieSceneSection* Section : Track->GetAllSections())
				{
					if (!Section)
					{
						return false;
					}
					if (Section == MutableSection)
					{
						continue;
					}
					FSectionCurves& Curves = OutCurves.AddDefaulted_GetRef();
					Curves.Section = Section;
					if (!SnapshotChannels(Section, Curves.Bytes))
					{
						return false;
					}
				}
			}
			return true;
		}

		bool CurvesUnchanged(const TArray<FSectionCurves>& Snapshots)
		{
			for (const FSectionCurves& Snapshot : Snapshots)
			{
				TArray<uint8> Current;
				if (!Snapshot.Section.IsValid() || !SnapshotChannels(Snapshot.Section.Get(), Current)
					|| Current != Snapshot.Bytes)
				{
					return false;
				}
			}
			return true;
		}
	}

	bool FSession::Capture(FString& Error)
	{
		TRACE_CPUPROFILER_EVENT_SCOPE(MotionTrail_Capture);
		if (HasChanges())
		{
			Error = TEXT("Apply or reset the pending preview before capturing another control.");
			return false;
		}
		TGuardValue<bool> CaptureGuard(bApplying, true);
		const TSharedPtr<ISequencer> CurrentSequencer = ULevelSequenceEditorBlueprintLibrary::GetCurrentSequencer();
		ULevelSequence* CurrentSequence = CurrentSequencer
			? Cast<ULevelSequence>(CurrentSequencer->GetFocusedMovieSceneSequence()) : nullptr;
		if (!CurrentSequence || !CurrentSequence->GetMovieScene())
		{
			Error = TEXT("Open a Level Sequence in Sequencer first.");
			return false;
		}
		if (CurrentSequencer->GetPlaybackStatus() == EMovieScenePlayerStatus::Playing || LocalOffset.ContainsNaN())
		{
			Error = TEXT("Stop playback and provide a finite offset before capturing.");
			return false;
		}

		UControlRig* SelectedRig = nullptr;
		UMovieSceneControlRigParameterTrack* SelectedTrack = nullptr;
		FName SelectedName;
		int32 SelectionCount = 0;
		for (const FControlRigSequencerBindingProxy& Binding : UControlRigSequencerEditorLibrary::GetControlRigs(CurrentSequence))
		{
			if (!Binding.ControlRig || !Binding.Track)
			{
				continue;
			}
			for (const FName Name : UControlRigSequencerEditorLibrary::GetSelectedControlRigControls(Binding.ControlRig))
			{
				SelectedRig = Binding.ControlRig;
				SelectedTrack = Binding.Track;
				SelectedName = Name;
				++SelectionCount;
			}
		}
		if (SelectionCount != 1)
		{
			Error = TEXT("Select exactly one Control Rig control in the focused sequence.");
			return false;
		}

		const UMovieScene* MovieScene = CurrentSequence->GetMovieScene();
		const TRange<FFrameNumber> Range = MovieScene->GetPlaybackRange();
		if (!Range.HasLowerBound() || !Range.HasUpperBound() || Range.IsEmpty()
			|| (Range.GetUpperBound().IsInclusive() && Range.GetUpperBoundValue().Value == MAX_int32)
			|| (Range.GetLowerBound().IsExclusive() && Range.GetLowerBoundValue().Value == MAX_int32))
		{
			Error = TEXT("The sequence needs a finite, non-empty playback range.");
			return false;
		}
		const FFrameRate TickRate = MovieScene->GetTickResolution();
		const FFrameRate DisplayRate = MovieScene->GetDisplayRate();
		if (TickRate.Numerator <= 0 || TickRate.Denominator <= 0 || DisplayRate.Numerator <= 0 || DisplayRate.Denominator <= 0)
		{
			Error = TEXT("The sequence has an invalid frame rate.");
			return false;
		}
		const int32 Start = FFrameRate::TransformTime(FFrameTime(UE::MovieScene::DiscreteInclusiveLower(Range)), TickRate, DisplayRate).CeilToFrame().Value;
		const int32 EndExclusive = FFrameRate::TransformTime(FFrameTime(UE::MovieScene::DiscreteExclusiveUpper(Range)), TickRate, DisplayRate).CeilToFrame().Value;
		const int64 Count = static_cast<int64>(EndExclusive) - Start;
		if (Count < 3 || Count > 2000)
		{
			Error = TEXT("Playback range must contain between 3 and 2000 display frames.");
			return false;
		}
		TArray<FFrameNumber> NewFrames;
		NewFrames.Reserve(static_cast<int32>(Count));
		for (int32 Index = 0; Index < Count; ++Index)
		{
			NewFrames.Add(FFrameNumber(Start + Index));
		}
		TRACE_COUNTER_SET(MotionTrailSampleCount, Count);
		TArray<FTransform> NewTransforms = UControlRigSequencerEditorLibrary::GetControlRigWorldTransforms(
			CurrentSequence, SelectedRig, SelectedName, NewFrames);
		if (NewTransforms.Num() != NewFrames.Num())
		{
			Error = TEXT("Could not sample the selected control's world transforms.");
			return false;
		}
		for (const FTransform& Transform : NewTransforms)
		{
			if (!Transform.IsValid())
			{
				Error = TEXT("The selected control produced an invalid transform.");
				return false;
			}
		}

		ClearStrokeHistory();
		Sequence = CurrentSequence;
		Rig = SelectedRig;
		Track = SelectedTrack;
		Sequencer = CurrentSequencer;
		ControlName = SelectedName;
		CapturedOffset = LocalOffset;
		CapturedRange = Range;
		CapturedDisplayRate = DisplayRate;
		CapturedTickRate = TickRate;
		Frames = MoveTemp(NewFrames);
		Transforms = MoveTemp(NewTransforms);
		Points = MakeOffsetTrail(Transforms, CapturedOffset);
		OriginalPoints = Points;
		ClearHelper();
		bNeedsRecapture = false;
		StrokeStatus.Reset();
		Error.Reset();
		return true;
	}

	bool FSession::CaptureHelper(FString& Error)
	{
		TRACE_CPUPROFILER_EVENT_SCOPE(MotionTrail_CaptureHelper);
		if (HasChanges())
		{
			Error = TEXT("Apply or reset the pending preview before changing the helper.");
			return false;
		}
		TGuardValue<bool> CaptureGuard(bApplying, true);
		if (!HasValidSource())
		{
			Error = TEXT("Capture the trail control first.");
			return false;
		}
		if (Sequencer.Pin()->GetPlaybackStatus() == EMovieScenePlayerStatus::Playing)
		{
			Error = TEXT("Stop playback before capturing the helper.");
			return false;
		}
		const TArray<FName> Selected = UControlRigSequencerEditorLibrary::GetSelectedControlRigControls(Rig.Get());
		if (Selected.Num() != 1 || Selected[0] == ControlName)
		{
			Error = TEXT("Select only the translation helper on the same Control Rig.");
			return false;
		}
		FRigControlElement* Helper = Rig->FindControl(Selected[0]);
		if (!Helper)
		{
			Error = TEXT("The selected helper is unavailable.");
			return false;
		}
		const ERigControlType Type = Rig->GetHierarchy()->GetControlSettingsTopology(Helper).ControlType;
		if (Type != ERigControlType::Position && Type != ERigControlType::Transform
			&& Type != ERigControlType::TransformNoScale && Type != ERigControlType::EulerTransform)
		{
			Error = TEXT("The helper must support translation.");
			return false;
		}
		TArray<FTransform> NewTransforms = UControlRigSequencerEditorLibrary::GetControlRigWorldTransforms(
			Sequence.Get(), Rig.Get(), Selected[0], Frames);
		if (NewTransforms.Num() != Frames.Num())
		{
			Error = TEXT("Could not sample the helper control.");
			return false;
		}
		for (const FTransform& Transform : NewTransforms)
		{
			if (!Transform.IsValid())
			{
				Error = TEXT("The helper control produced an invalid transform.");
				return false;
			}
		}
		HelperName = Selected[0];
		HelperTransforms = MoveTemp(NewTransforms);
		Rig->SelectControl(ControlName, true);
		SolveMode = ESolveMode::Rotation;
		ClearStrokeHistory();
		Error.Reset();
		return true;
	}

	void FSession::ClearHelper()
	{
		ClearStrokeHistory();
		if (Rig.IsValid() && HelperName != NAME_None && HelperName != ControlName)
		{
			Rig->SelectControl(HelperName, false);
		}
		HelperName = NAME_None;
		HelperTransforms.Reset();
		ConstrainPreview();
	}

	bool FSession::HasPreview() const
	{
		const TSharedPtr<ISequencer> CurrentSequencer = Sequencer.Pin();
		return CurrentSequencer && Sequence.IsValid() && Rig.IsValid() && Track.IsValid()
			&& CurrentSequencer == ULevelSequenceEditorBlueprintLibrary::GetCurrentSequencer()
			&& CurrentSequencer->GetFocusedMovieSceneSequence() == Sequence.Get()
			&& Points.Num() == Frames.Num() && OriginalPoints.Num() == Frames.Num()
			&& Frames.Num() == Transforms.Num() && !Frames.IsEmpty();
	}

	bool FSession::HasValidSource() const
	{
		return !bNeedsRecapture && CapturedOffset.Equals(LocalOffset) && HasPreview();
	}

	bool FSession::AdoptLegacyLayer(FString& Error)
	{
		if (!HasValidSource() || !Sequencer.Pin()->IsAllowedToChange())
		{
			Error = TEXT("Capture a control in an editable sequence before adopting a layer.");
			return false;
		}
		if (!GEditor || !GEditor->CanTransact() || !GEditor->Trans || GEditor->Trans->IsActive() || GIsTransacting)
		{
			Error = TEXT("An undo transaction is not available. Finish the current edit first.");
			return false;
		}
		if (Sequence->GetAssetUserDataOfClass(UMotionTrailLayerData::StaticClass()))
		{
			Error = TEXT("This sequence already has a registered brush layer.");
			return false;
		}
		const TArray<UAnimLayer*> Layers = UControlRigSequencerEditorLibrary::GetAnimLayers(false);
		int32 FoundIndex = INDEX_NONE;
		for (int32 Index = 1; Index < Layers.Num(); ++Index)
		{
			if (UControlRigSequencerEditorLibrary::GetAnimLayerProperties(Index).Name == TEXT("Motion Trail Brush"))
			{
				if (FoundIndex != INDEX_NONE)
				{
					Error = TEXT("More than one layer is named Motion Trail Brush. Rename the others before adopting.");
					return false;
				}
				FoundIndex = Index;
			}
		}
		if (FoundIndex == INDEX_NONE
			|| UControlRigSequencerEditorLibrary::GetAnimLayerProperties(FoundIndex).Type != EControlRigAnimLayerType::Additive)
		{
			Error = TEXT("No unique additive layer named Motion Trail Brush was found.");
			return false;
		}
		UMotionTrailLayerData* Probe = NewObject<UMotionTrailLayerData>();
		Probe->Layer = Layers[FoundIndex];
		const FObjectPropertyBase* LayerProperty = FindFProperty<FObjectPropertyBase>(UMotionTrailLayerData::StaticClass(), GET_MEMBER_NAME_CHECKED(UMotionTrailLayerData, Layer));
		UObject* LayerObject = LayerProperty ? LayerProperty->GetObjectPropertyValue_InContainer(Probe) : nullptr;
		UFunction* GetSections = LayerObject ? LayerObject->FindFunction(TEXT("GetSections")) : nullptr;
		const FArrayProperty* SectionsProperty = GetSections ? FindFProperty<FArrayProperty>(GetSections, TEXT("OutSections")) : nullptr;
		const FObjectPropertyBase* InnerProperty = SectionsProperty ? CastField<FObjectPropertyBase>(SectionsProperty->Inner) : nullptr;
		struct FSectionParameters { TArray<UMovieSceneSection*> Sections; };
		if (!GetSections || GetSections->NumParms != 1 || GetSections->ParmsSize != sizeof(FSectionParameters)
			|| !SectionsProperty || !SectionsProperty->HasAnyPropertyFlags(CPF_OutParm)
			|| SectionsProperty->GetOffset_ForInternal() != STRUCT_OFFSET(FSectionParameters, Sections)
			|| !InnerProperty || InnerProperty->PropertyClass != UMovieSceneSection::StaticClass())
		{
			Error = TEXT("This Unreal version cannot safely inspect the existing layer.");
			return false;
		}
		FSectionParameters Parameters;
		LayerObject->ProcessEvent(GetSections, &Parameters);
		if (Parameters.Sections.IsEmpty())
		{
			Error = TEXT("The existing layer contains no sections to adopt.");
			return false;
		}
		for (UMovieSceneSection* Section : Parameters.Sections)
		{
			const UMovieSceneTrack* Owner = Section ? Section->GetTypedOuter<UMovieSceneTrack>() : nullptr;
			if (!Cast<UMovieSceneControlRigParameterSection>(Section) || !Owner
				|| Section->GetTypedOuter<UMovieScene>() != Sequence->GetMovieScene()
				|| !Owner->GetAllSections().Contains(Section) || !Section->GetBlendType().IsValid()
				|| Section->GetBlendType().Get() != EMovieSceneBlendType::Additive)
			{
				Error = TEXT("The existing layer contains unsupported or invalid sections.");
				return false;
			}
		}
		{
			const FScopedTransaction Transaction(LOCTEXT("AdoptTrailLayer", "Adopt Motion Trail Brush Layer"));
			Sequence->Modify();
			UMotionTrailLayerData* Data = NewObject<UMotionTrailLayerData>(Sequence.Get(), NAME_None, RF_Transactional);
			Data->Modify();
			Data->Layer = Layers[FoundIndex];
			for (UMovieSceneSection* Section : Parameters.Sections)
			{
				Data->Sections.AddUnique(Section);
			}
			Sequence->AddAssetUserData(Data);
		}
		Error.Reset();
		return true;
	}

	bool FSession::HasChanges() const
	{
		if (Points.Num() != OriginalPoints.Num())
		{
			return false;
		}
		for (int32 Index = 0; Index < Points.Num(); ++Index)
		{
			if (!Points[Index].Position.Equals(OriginalPoints[Index].Position, 0.001))
			{
				return true;
			}
		}
		return false;
	}

	bool FSession::BeginStroke()
	{
		if (bHasActiveStroke)
		{
			return false;
		}
		ActiveStroke.Points = Points;
		ActiveStroke.OriginalPoints = OriginalPoints;
		ActiveStroke.LocalOffset = LocalOffset;
		ActiveStroke.CapturedOffset = CapturedOffset;
		bHasActiveStroke = true;
		return true;
	}

	bool FSession::CommitStroke()
	{
		if (!bHasActiveStroke)
		{
			return false;
		}

		bool bChanged = !ActiveStroke.LocalOffset.Equals(LocalOffset, 0.001)
			|| !ActiveStroke.CapturedOffset.Equals(CapturedOffset, 0.001)
			|| ActiveStroke.Points.Num() != Points.Num()
			|| ActiveStroke.OriginalPoints.Num() != OriginalPoints.Num();
		const auto ArePointsEqual = [](const TArray<FPoint>& A, const TArray<FPoint>& B)
		{
			if (A.Num() != B.Num())
			{
				return false;
			}
			for (int32 Index = 0; Index < A.Num(); ++Index)
			{
				if (A[Index].bLocked != B[Index].bLocked || !A[Index].Position.Equals(B[Index].Position, 0.001))
				{
					return false;
				}
			}
			return true;
		};
		bChanged |= !ArePointsEqual(ActiveStroke.Points, Points)
			|| !ArePointsEqual(ActiveStroke.OriginalPoints, OriginalPoints);
		if (bChanged)
		{
			StrokeHistory.Add(MoveTemp(ActiveStroke));
		}
		ActiveStroke = FStrokeSnapshot();
		bHasActiveStroke = false;
		return true;
	}

	bool FSession::CancelStroke()
	{
		if (!bHasActiveStroke)
		{
			return false;
		}
		RestoreStrokeSnapshot(MoveTemp(ActiveStroke));
		ActiveStroke = FStrokeSnapshot();
		bHasActiveStroke = false;
		return true;
	}

	bool FSession::UndoStroke()
	{
		if (bHasActiveStroke || StrokeHistory.IsEmpty())
		{
			return false;
		}
		FStrokeSnapshot Snapshot = MoveTemp(StrokeHistory.Last());
		StrokeHistory.Pop(EAllowShrinking::No);
		RestoreStrokeSnapshot(MoveTemp(Snapshot));
		return true;
	}

	void FSession::ResetPreview()
	{
		Points = OriginalPoints;
		ClearStrokeHistory();
	}

	void FSession::ClearStrokeHistory()
	{
		StrokeHistory.Reset();
		ActiveStroke = FStrokeSnapshot();
		bHasActiveStroke = false;
	}

	void FSession::RestoreStrokeSnapshot(FStrokeSnapshot&& Snapshot)
	{
		Points = MoveTemp(Snapshot.Points);
		OriginalPoints = MoveTemp(Snapshot.OriginalPoints);
		LocalOffset = Snapshot.LocalOffset;
		CapturedOffset = Snapshot.CapturedOffset;
	}

	void FSession::ConstrainPreview()
	{
		if (SolveMode != ESolveMode::Rotation || HelperName != NAME_None || Points.Num() != Transforms.Num())
		{
			return;
		}
		for (int32 Index = 0; Index < Points.Num(); ++Index)
		{
			const FVector Pivot = Transforms[Index].GetTranslation();
			const FVector OriginalDirection = OriginalPoints[Index].Position - Pivot;
			if (Points[Index].bLocked)
			{
				continue;
			}
			const double RadiusAtFrame = OriginalDirection.Length();
			const FVector Direction = (Points[Index].Position - Pivot).GetSafeNormal();
			Points[Index].Position = Pivot + (Direction.IsNearlyZero() ? OriginalDirection.GetSafeNormal() : Direction) * RadiusAtFrame;
		}
	}

	bool FSession::MoveOffset(const FVector& WorldDelta, int32 SampleIndex)
	{
		if (!Transforms.IsValidIndex(SampleIndex) || WorldDelta.ContainsNaN()
			|| Points.Num() != Transforms.Num() || OriginalPoints.Num() != Transforms.Num())
		{
			return false;
		}
		const FVector LocalDelta = Transforms[SampleIndex].InverseTransformVector(WorldDelta);
		if (LocalDelta.ContainsNaN() || !Transforms[SampleIndex].TransformVector(LocalDelta).Equals(WorldDelta, 0.001))
		{
			return false;
		}
		LocalOffset += LocalDelta;
		CapturedOffset = LocalOffset;
		for (int32 Index = 0; Index < Transforms.Num(); ++Index)
		{
			const FVector NewOriginal = Transforms[Index].TransformPosition(LocalOffset);
			Points[Index].Position += NewOriginal - OriginalPoints[Index].Position;
			OriginalPoints[Index].Position = NewOriginal;
		}
		ConstrainPreview();
		return true;
	}

	bool FSession::Apply(FString& Error)
	{
		TRACE_CPUPROFILER_EVENT_SCOPE(MotionTrail_ApplyStroke);
		TGuardValue<bool> ApplyGuard(bApplying, true);
		const TSharedPtr<ISequencer> CurrentSequencer = Sequencer.Pin();
		if (!CapturedOffset.Equals(LocalOffset))
		{
			Error = TEXT("The offset changed. Capture again before applying.");
			return false;
		}
		if (!HasValidSource() || !CurrentSequencer->IsAllowedToChange()
			|| CurrentSequencer->GetPlaybackStatus() == EMovieScenePlayerStatus::Playing)
		{
			Error = TEXT("Stop playback and ensure the captured sequence is editable.");
			return false;
		}
		if (!GEditor || !GEditor->CanTransact() || !GEditor->Trans || GEditor->Trans->IsActive() || GIsTransacting)
		{
			Error = TEXT("An undo transaction is not available. Finish the current edit first.");
			return false;
		}
		TArray<UE::AIE::FControlRigAndControlsAndTrack> SelectedRigs;
		TArray<UE::AIE::FObjectAndTrack> SelectedObjects;
		UE::AIE::FSequencerSelected::GetSelectedControlRigsAndBoundObjects(CurrentSequencer.Get(), SelectedRigs, SelectedObjects);
		const bool bHasHelper = HelperName != NAME_None;
		if (SelectedRigs.Num() != 1 || !SelectedObjects.IsEmpty() || SelectedRigs[0].Track != Track.Get()
			|| SelectedRigs[0].ControlRig != Rig.Get() || SelectedRigs[0].Controls.Num() != (bHasHelper ? 2 : 1)
			|| !SelectedRigs[0].Controls.Contains(ControlName)
			|| (bHasHelper && !SelectedRigs[0].Controls.Contains(HelperName)))
		{
			Error = TEXT("Select only the captured trail control and its helper, with no other Sequencer objects.");
			return false;
		}
		FRigControlElement* Control = Rig->FindControl(ControlName);
		if (!Control || Rig->IsAdditive())
		{
			Error = TEXT("The control is unavailable or belongs to a layered Control Rig.");
			return false;
		}
		if (!Rig->GetWorld() || !FConstraintsManagerController::Get(Rig->GetWorld()).GetParentConstraints(UTransformableControlHandle::ComputeHash(Rig.Get(), ControlName), true).IsEmpty()
			|| (bHasHelper && !FConstraintsManagerController::Get(Rig->GetWorld()).GetParentConstraints(UTransformableControlHandle::ComputeHash(Rig.Get(), HelperName), true).IsEmpty()))
		{
			Error = TEXT("Constrained controls are not supported.");
			return false;
		}
		const FControlSettingsTopology& ControlSettings = Rig->GetHierarchy()->GetControlSettingsTopology(Control);
		const ERigControlType Type = ControlSettings.ControlType;
		const ERigControlAxis PrimaryAxis = ControlSettings.PrimaryAxis;
		const bool bTransform = Type == ERigControlType::Transform || Type == ERigControlType::TransformNoScale || Type == ERigControlType::EulerTransform;
		if ((!bTransform && (SolveMode != ESolveMode::Translation || Type != ERigControlType::Position))
			&& (!bTransform && (SolveMode != ESolveMode::Rotation || Type != ERigControlType::Rotator)))
		{
			Error = TEXT("The selected control does not support the chosen translation or rotation solve.");
			return false;
		}
		FRigControlElement* HelperControl = bHasHelper ? Rig->FindControl(HelperName) : nullptr;
		if (bHasHelper && (SolveMode != ESolveMode::Rotation || HelperTransforms.Num() != Frames.Num() || !HelperControl))
		{
			Error = TEXT("A valid helper requires rotation-only mode. Capture the helper again.");
			return false;
		}
		ERigControlType HelperType = ERigControlType::Bool;
		ERigControlAxis HelperPrimaryAxis = ERigControlAxis::X;
		if (HelperControl)
		{
			const FControlSettingsTopology& HelperSettings = Rig->GetHierarchy()->GetControlSettingsTopology(HelperControl);
			HelperType = HelperSettings.ControlType;
			HelperPrimaryAxis = HelperSettings.PrimaryAxis;
			if (HelperType != ERigControlType::Position && HelperType != ERigControlType::Transform
				&& HelperType != ERigControlType::TransformNoScale && HelperType != ERigControlType::EulerTransform)
			{
				Error = TEXT("The helper no longer supports translation.");
				return false;
			}
		}
		UMovieScene* MovieScene = Sequence->GetMovieScene();
		if (!MovieScene || MovieScene->GetPlaybackRange() != CapturedRange
			|| MovieScene->GetDisplayRate() != CapturedDisplayRate || MovieScene->GetTickResolution() != CapturedTickRate)
		{
			Error = TEXT("The sequence range or frame rate changed. Capture again.");
			return false;
		}
		UMotionTrailLayerData* LayerData = Cast<UMotionTrailLayerData>(Sequence->GetAssetUserDataOfClass(UMotionTrailLayerData::StaticClass()));
		const TArray<UAnimLayer*> Layers = UControlRigSequencerEditorLibrary::GetAnimLayers(false);
		int32 LayerIndex = LayerData && LayerData->Layer ? Layers.IndexOfByKey(LayerData->Layer.Get()) : INDEX_NONE;
		const bool bMissingStoredLayer = LayerData && LayerData->Layer && LayerIndex == INDEX_NONE;
		if (LayerIndex == 0)
		{
			Error = TEXT("The stored brush layer is the base layer and cannot be edited.");
			return false;
		}
		if (bMissingStoredLayer)
		{
			for (UMovieSceneSection* Section : LayerData->Sections)
			{
				const UMovieSceneTrack* Owner = Section ? Section->GetTypedOuter<UMovieSceneTrack>() : nullptr;
				if (Owner && Owner->GetAllSections().Contains(Section))
				{
					Error = TEXT("The stored brush layer is missing but its sections still exist. Resolve the layer before painting.");
					return false;
				}
			}
		}
		if (LayerIndex != INDEX_NONE)
		{
			const FControlRigAnimLayerProperties Properties = UControlRigSequencerEditorLibrary::GetAnimLayerProperties(LayerIndex);
			if (!Properties.bActive || Properties.bLock || Properties.Type != EControlRigAnimLayerType::Additive)
			{
				Error = TEXT("The Motion Trail Brush layer must be active, unlocked, and additive.");
				return false;
			}
		}
		else
		{
			for (int32 Index = 1; Index < Layers.Num(); ++Index)
			{
				if (UControlRigSequencerEditorLibrary::GetAnimLayerProperties(Index).Name == TEXT("Motion Trail Brush"))
				{
					Error = TEXT("An unowned Motion Trail Brush layer already exists. Use Adopt existing brush layer or rename it.");
					return false;
				}
			}
		}
		const TArray<UMovieSceneSection*> OriginalSections = Track->GetAllSections();
		UMovieSceneSection* OwnedSection = nullptr;
		if (LayerData && LayerIndex != INDEX_NONE)
		{
			for (UMovieSceneSection* Section : LayerData->Sections)
			{
				if (Section && Section->GetTypedOuter<UMovieSceneTrack>() == Track.Get())
				{
					if (OwnedSection || !OriginalSections.Contains(Section))
					{
						Error = TEXT("The brush layer's sections changed. Recapture after resolving the layer.");
						return false;
					}
					OwnedSection = Section;
				}
			}
		}
		for (UMovieSceneSection* Section : OriginalSections)
		{
			const UMovieSceneControlRigParameterSection* RigSection = Cast<UMovieSceneControlRigParameterSection>(Section);
			if (!RigSection || !RigSection->GetConstraintsChannels().IsEmpty() || RigSection->HasSpaceChannel(ControlName)
				|| (bHasHelper && RigSection->HasSpaceChannel(HelperName)))
			{
				Error = TEXT("Constrained or space-switched controls are not supported.");
				return false;
			}
		}
		if (OriginalSections.IsEmpty())
		{
			Error = TEXT("The selected control has no source section.");
			return false;
		}
		TArray<FSectionCurves> OriginalCurves;
		if (!SnapshotScene(MovieScene, OwnedSection, OriginalCurves))
		{
			Error = TEXT("Could not verify the source animation channels.");
			return false;
		}
		TArray<uint8> OwnedChannelsBefore;
		TMap<FName, bool> OwnedMasksBefore;
		if (OwnedSection)
		{
			const UMovieSceneControlRigParameterSection* OwnedRigSection = Cast<UMovieSceneControlRigParameterSection>(OwnedSection);
			if (!OwnedRigSection || !SnapshotChannels(OwnedSection, OwnedChannelsBefore))
			{
				Error = TEXT("Could not snapshot the existing brush layer.");
				return false;
			}
			for (const FRigControlElement* ExistingControl : Rig->GetAvailableControls())
			{
				OwnedMasksBefore.Add(ExistingControl->GetFName(), OwnedRigSection->GetControlNameMask(ExistingControl->GetFName()));
			}
		}
		const TWeakObjectPtr<UMotionTrailLayerData> PreviousLayerData = LayerData;
		const TArray<TObjectPtr<UMovieSceneSection>> PreviousOwnedSections = LayerData ? LayerData->Sections : TArray<TObjectPtr<UMovieSceneSection>>();
		UAnimLayer* PreviousLayer = LayerData ? LayerData->Layer.Get() : nullptr;
		
		if (bAlwaysResample)
		{
			const TArray<FTransform> CurrentTransforms = [&]
			{
				TRACE_CPUPROFILER_EVENT_SCOPE(MotionTrail_ResampleSource);
				return UControlRigSequencerEditorLibrary::GetControlRigWorldTransforms(Sequence.Get(), Rig.Get(), ControlName, Frames);
			}();
			if (CurrentTransforms.Num() != Transforms.Num())
			{
				Error = TEXT("Could not re-sample the captured control.");
				return false;
			}
			TArray<FTransform> CurrentHelperTransforms;
			if (bHasHelper)
			{
				CurrentHelperTransforms = UControlRigSequencerEditorLibrary::GetControlRigWorldTransforms(Sequence.Get(), Rig.Get(), HelperName, Frames);
				if (CurrentHelperTransforms.Num() != HelperTransforms.Num())
				{
					Error = TEXT("Could not re-sample the helper control.");
					return false;
				}
			}
			
			for (int32 Index = 0; Index < Frames.Num(); ++Index)
			{
				if (!CurrentTransforms[Index].Equals(Transforms[Index], 0.001) || (bHasHelper && !CurrentHelperTransforms[Index].Equals(HelperTransforms[Index], 0.001)))
				{
					Error = TEXT("The control animation changed after capture. Capture again.");
					return false;
				}
			}
		}
		
		TArray<FTransform> Targets;
		Targets.Reserve(Frames.Num());
		bool bChanged = false;
		int32 ChangedCount = 0;
		int32 FirstChanged = INDEX_NONE;
		int32 LastChanged = INDEX_NONE;
		for (int32 Index = 0; Index < Frames.Num(); ++Index)
		{
			const bool bPointChanged = !Points[Index].Position.Equals(OriginalPoints[Index].Position, 0.001);
			bChanged |= bPointChanged;
			ChangedCount += bPointChanged ? 1 : 0;
			if (bPointChanged)
			{
				FirstChanged = FirstChanged == INDEX_NONE ? Index : FirstChanged;
				LastChanged = Index;
			}
			FTransform Target;
			if (!SolvePoint(Transforms[Index], CapturedOffset, Points[Index].Position, SolveMode, Target))
			{
				if (!bHasHelper)
				{
					Error = TEXT("Could not solve the trail. Rotation requires a nonzero offset and target direction.");
					return false;
				}
				Target = Transforms[Index];
			}
			Targets.Add(Target);
		}
		TRACE_COUNTER_SET(MotionTrailSampleCount, Frames.Num());
		TRACE_COUNTER_SET(MotionTrailChangedCount, ChangedCount);
		if (!bChanged)
		{
			Error = TEXT("The preview has not changed.");
			return false;
		}

		TArray<FFrameNumber> WriteFrames = Frames;
		TArray<FTransform> WriteTargets = Targets;
		TArray<FFrameNumber> UnaffectedSubframes;
		TArray<FTransform> OriginalSubframes;
		bool bSparse = LayerIndex == INDEX_NONE && !bHasHelper && !bLoop && LastChanged - FirstChanged + 3 < Frames.Num();
		if (bSparse)
		{
			const int32 FirstKey = FMath::Max(0, FirstChanged - 1);
			const int32 LastKey = FMath::Min(Frames.Num() - 1, LastChanged + 1);
			WriteFrames.Reset();
			WriteTargets.Reset();
			for (int32 Index = FirstKey; Index <= LastKey; ++Index)
			{
				WriteFrames.Add(Frames[Index]);
				WriteTargets.Add(Targets[Index]);
			}
			for (int32 Index = 0; Index + 1 < Frames.Num(); ++Index)
			{
				if (Index >= FirstKey && Index < LastKey)
				{
					continue;
				}
				const int64 Left = FFrameRate::TransformTime(FFrameTime(Frames[Index]), CapturedDisplayRate, CapturedTickRate).RoundToFrame().Value;
				const int64 Right = FFrameRate::TransformTime(FFrameTime(Frames[Index + 1]), CapturedDisplayRate, CapturedTickRate).RoundToFrame().Value;
				if (Right - Left > 1)
				{
					UnaffectedSubframes.Add(FFrameNumber(static_cast<int32>(Left + (Right - Left) / 2)));
				}
			}
			if (!UnaffectedSubframes.IsEmpty())
			{
				TRACE_CPUPROFILER_EVENT_SCOPE(MotionTrail_SampleOutsideBefore);
				OriginalSubframes = UControlRigSequencerEditorLibrary::GetControlRigWorldTransforms(
					Sequence.Get(), Rig.Get(), ControlName, UnaffectedSubframes, EMovieSceneTimeUnit::TickResolution);
				if (OriginalSubframes.Num() != UnaffectedSubframes.Num())
				{
					Error = TEXT("Could not verify subframes outside the painted range.");
					return false;
				}
			}
		}
		TRACE_COUNTER_SET(MotionTrailWriteCount, WriteFrames.Num());

		bool bSuccess = false;
		TArray<FTransform> Actual;
		{
			const FScopedTransaction Transaction(LOCTEXT("ApplyTrail", "Apply Motion Trail Brush"));
			MovieScene->Modify();
			if (LayerIndex == INDEX_NONE)
			{
				Sequence->Modify();
				LayerIndex = UControlRigSequencerEditorLibrary::AddAnimLayerFromSelection();
				OwnedSection = Track->GetSectionToKey(ControlName);
				const TArray<UAnimLayer*> NewLayers = UControlRigSequencerEditorLibrary::GetAnimLayers(false);
				if (NewLayers.IsValidIndex(LayerIndex) && LayerIndex > 0)
				{
					if (!LayerData)
					{
						LayerData = NewObject<UMotionTrailLayerData>(Sequence.Get(), NAME_None, RF_Transactional);
						Sequence->AddAssetUserData(LayerData);
					}
					LayerData->Modify();
					if (bMissingStoredLayer)
					{
						LayerData->Sections.Reset();
					}
					LayerData->Layer = NewLayers[LayerIndex];
					FControlRigAnimLayerProperties Properties = UControlRigSequencerEditorLibrary::GetAnimLayerProperties(LayerIndex);
					Properties.Name = TEXT("Motion Trail Brush");
					UControlRigSequencerEditorLibrary::SetAnimLayerProperties(LayerIndex, Properties);
				}
			}
			else
			{
				UControlRigSequencerEditorLibrary::AddSelectedToAnimLayer(LayerIndex);
				if (!OwnedSection)
				{
					for (UMovieSceneSection* Section : Track->GetAllSections())
					{
						if (!OriginalSections.Contains(Section))
						{
							if (OwnedSection)
							{
								OwnedSection = nullptr;
								break;
							}
							OwnedSection = Section;
						}
					}
				}
			}
			UMovieSceneControlRigParameterSection* NewSection = Cast<UMovieSceneControlRigParameterSection>(OwnedSection);
			if (LayerIndex > 0 && LayerData && NewSection && NewSection->GetBlendType().IsValid()
				&& NewSection->GetBlendType().Get() == EMovieSceneBlendType::Additive
				&& NewSection->GetControlNameMask(ControlName)
				&& (!bHasHelper || NewSection->GetControlNameMask(HelperName)))
			{
				LayerData->Modify();
				LayerData->Sections.AddUnique(NewSection);
				NewSection->Modify();
				if (!OriginalSections.Contains(NewSection))
				{
					NewSection->SetRange(MovieScene->GetPlaybackRange());
				}
				Track->Modify();
				Track->SetSectionToKey(NewSection, ControlName);
				if (bHasHelper)
				{
					Track->SetSectionToKey(NewSection, HelperName);
				}
				TArray<FFloatChannelKeyBatch> FullRangeBatches;
				TRACE_CPUPROFILER_EVENT_SCOPE(MotionTrail_WriteAndVerify);
				{
#if 1
					TRACE_CPUPROFILER_EVENT_SCOPE(MotionTrail_WriteControlKeys);
					UControlRigSequencerEditorLibrary::SetControlRigWorldTransforms(Sequence.Get(), Rig.Get(), ControlName, WriteFrames, WriteTargets);
#else
					// WIP to use the new batch key writing API, which is faster and more efficient than the above SetControlRigWorldTransforms call.
					TRACE_CPUPROFILER_EVENT_SCOPE(MotionTrail_WriteSectionChannels);
					const TArray<FName> ControlNames{ControlName};
					const TArray<FArrayOfRigControlValues> ValueSamples = UControlRigSequencerEditorLibrary::GetControlValues(
						Sequence.Get(), Rig.Get(), ControlNames, Frames);
					const TArray<FArrayOfRigControlTransforms> GlobalSamples = UControlRigSequencerEditorLibrary::BatchGetControlTransforms(
						Sequence.Get(), Rig.Get(), ControlNames, Frames, EControlRigTransformSpace::Global);
					if (ValueSamples.Num() == 1 && GlobalSamples.Num() == 1
						&& ValueSamples[0].Values.Num() == Frames.Num()
						&& GlobalSamples[0].Transforms.Num() == Frames.Num())
					{
						TArray<FFloatChannelKeyBatch> WriteBatches;
						const bool bWriteTranslation = SolveMode == ESolveMode::Translation;
						const bool bWriteRotation = SolveMode == ESolveMode::Rotation;
						bSuccess = BuildControlKeyBatches(NewSection, ControlName, Type, PrimaryAxis, Frames, CapturedDisplayRate,
							CapturedTickRate, Transforms, ValueSamples[0].Values, GlobalSamples[0].Transforms, WriteFrames, WriteTargets,
							bWriteTranslation, bWriteRotation, WriteBatches)
							&& (!bSparse || BuildControlKeyBatches(NewSection, ControlName, Type, PrimaryAxis, Frames, CapturedDisplayRate,
								CapturedTickRate, Transforms, ValueSamples[0].Values, GlobalSamples[0].Transforms, Frames, Targets,
								bWriteTranslation, bWriteRotation, FullRangeBatches));
						if (bSuccess)
						{
							bSuccess = ApplyControlKeyBatches(NewSection, ControlName, Type, WriteBatches);
							if (bSuccess)
							{
								CurrentSequencer->NotifyMovieSceneDataChanged(EMovieSceneDataChangeType::TrackValueChanged);
							}
						}
					}
#endif
				}

				if (bSuccess && bHasHelper)
				{
					TRACE_CPUPROFILER_EVENT_SCOPE(MotionTrail_HelperCorrection);
					const TArray<FTransform> AfterRotation = UControlRigSequencerEditorLibrary::GetControlRigWorldTransforms(Sequence.Get(), Rig.Get(), ControlName, Frames);
					const TArray<FTransform> HelperCurrentWorld = UControlRigSequencerEditorLibrary::GetControlRigWorldTransforms(Sequence.Get(), Rig.Get(), HelperName, Frames);
					TArray<FTransform> HelperTargets = HelperCurrentWorld;
					const TArray<FName> HelperNames{HelperName};
					const TArray<FArrayOfRigControlValues> HelperValueSamples = UControlRigSequencerEditorLibrary::GetControlValues(
						Sequence.Get(), Rig.Get(), HelperNames, Frames);
					const TArray<FArrayOfRigControlTransforms> HelperGlobalSamples = UControlRigSequencerEditorLibrary::BatchGetControlTransforms(
						Sequence.Get(), Rig.Get(), HelperNames, Frames, EControlRigTransformSpace::Global);
					if (AfterRotation.Num() != Frames.Num() || HelperCurrentWorld.Num() != Frames.Num()
						|| HelperValueSamples.Num() != 1 || HelperGlobalSamples.Num() != 1
						|| HelperValueSamples[0].Values.Num() != Frames.Num()
						|| HelperGlobalSamples[0].Transforms.Num() != Frames.Num())
					{
						bSuccess = false;
					}
					else
					{
						for (int32 Index = 0; Index < Frames.Num(); ++Index)
						{
							HelperTargets[Index].AddToTranslation(Points[Index].Position - AfterRotation[Index].TransformPosition(CapturedOffset));
						}
						TArray<FFloatChannelKeyBatch> HelperBatches;
						bSuccess = BuildControlKeyBatches(NewSection, HelperName, HelperType, HelperPrimaryAxis,
							Frames, CapturedDisplayRate, CapturedTickRate, HelperCurrentWorld, HelperValueSamples[0].Values,
							HelperGlobalSamples[0].Transforms, Frames, HelperTargets, true, false, HelperBatches);
						if (bSuccess)
						{
							bSuccess = ApplyControlKeyBatches(NewSection, HelperName, HelperType, HelperBatches);
							if (bSuccess)
							{
								CurrentSequencer->NotifyMovieSceneDataChanged(EMovieSceneDataChangeType::TrackValueChanged);
							}
						}
					}
				}
				const auto VerifyResult = [&]()
				{
					TRACE_CPUPROFILER_EVENT_SCOPE(MotionTrail_ResampleResult);
					Actual = UControlRigSequencerEditorLibrary::GetControlRigWorldTransforms(Sequence.Get(), Rig.Get(), ControlName, Frames);
					if (Actual.Num() != Targets.Num())
					{
						return false;
					}
					for (int32 Index = 0; Index < Actual.Num(); ++Index)
					{
						const FVector Expected = bHasHelper ? Points[Index].Position : Targets[Index].TransformPosition(CapturedOffset);
						if (!Actual[Index].TransformPosition(CapturedOffset).Equals(Expected, 0.1))
						{
							return false;
						}
					}
					if (!UnaffectedSubframes.IsEmpty())
					{
						const TArray<FTransform> After = UControlRigSequencerEditorLibrary::GetControlRigWorldTransforms(Sequence.Get(), Rig.Get(), ControlName, UnaffectedSubframes, EMovieSceneTimeUnit::TickResolution);
						if (After.Num() != OriginalSubframes.Num())
						{
							return false;
						}
						for (int32 Index = 0; Index < After.Num(); ++Index)
						{
							if (!After[Index].Equals(OriginalSubframes[Index], 0.001))
							{
								return false;
							}
						}
					}
					return true;
				};
				bool bResultValid = bSuccess && VerifyResult();
				if (bSuccess && bSparse && !bResultValid)
				{
					TRACE_CPUPROFILER_EVENT_SCOPE(MotionTrail_FullRangeFallback);
					if (ApplyControlKeyBatches(NewSection, ControlName, Type, FullRangeBatches))
					{
						CurrentSequencer->NotifyMovieSceneDataChanged(EMovieSceneDataChangeType::TrackValueChanged);
						bResultValid = VerifyResult();
					}
				}
				bSuccess &= bResultValid && CurvesUnchanged(OriginalCurves);
			}
		}
		if (!bSuccess)
		{
			const bool bUndone = GEditor->UndoTransaction(false);
			UMotionTrailLayerData* RestoredLayerData = Cast<UMotionTrailLayerData>(Sequence->GetAssetUserDataOfClass(UMotionTrailLayerData::StaticClass()));
			bool bRestored = bUndone && CurvesUnchanged(OriginalCurves)
				&& Track->GetAllSections() == OriginalSections
				&& UControlRigSequencerEditorLibrary::GetAnimLayers(false) == Layers
				&& RestoredLayerData == PreviousLayerData.Get()
				&& (!RestoredLayerData || (RestoredLayerData->Layer.Get() == PreviousLayer
					&& RestoredLayerData->Sections == PreviousOwnedSections));
			if (bRestored && OwnedSection)
			{
				TArray<uint8> RestoredChannels;
				const UMovieSceneControlRigParameterSection* RestoredSection = Cast<UMovieSceneControlRigParameterSection>(OwnedSection);
				bRestored = RestoredSection && SnapshotChannels(OwnedSection, RestoredChannels) && RestoredChannels == OwnedChannelsBefore;
				for (const TPair<FName, bool>& Mask : OwnedMasksBefore)
				{
					bRestored &= RestoredSection && RestoredSection->GetControlNameMask(Mask.Key) == Mask.Value;
				}
			}
			Error = bRestored ? TEXT("The layer could not reproduce the preview safely; the edit was undone. Capture again.")
				: TEXT("The rollback could not be verified. Inspect the layer and Undo History before further edits.");
			return false;
		}
		Transforms = MoveTemp(Actual);
		OriginalPoints = MakeOffsetTrail(Transforms, CapturedOffset);
		Points = OriginalPoints;
		ClearStrokeHistory();
		if (bHasHelper)
		{
			HelperTransforms = UControlRigSequencerEditorLibrary::GetControlRigWorldTransforms(Sequence.Get(), Rig.Get(), HelperName, Frames);
		}
		CurrentSequencer->NotifyMovieSceneDataChanged(EMovieSceneDataChangeType::TrackValueChanged);
		Error.Reset();
		return true;
	}
}

#undef LOCTEXT_NAMESPACE
