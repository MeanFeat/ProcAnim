#include "EditorExtensions/PAPinControlTrackEditor.h"

#include "ControlRig.h"
#include "ControlRigSequencerEditorLibrary.h"
#include "EditorExtensions/PAPinControlTrack.h"
#include "Framework/Application/SlateApplication.h"
#include "LevelSequence.h"
#include "MovieScene.h"
#include "MovieSceneBinding.h"
#include "ScopedTransaction.h"
#include "Sequencer/MovieSceneControlRigParameterTrack.h"
#include "Styling/AppStyle.h"
#include "Widgets/Images/SImage.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Text/STextBlock.h"

#define LOCTEXT_NAMESPACE "PAPinControlTrackEditor"

namespace
{
	bool IsTransformRigControl(const ERigControlType ControlType)
	{
		return ControlType == ERigControlType::Transform || ControlType == ERigControlType::TransformNoScale
			|| ControlType == ERigControlType::EulerTransform;
	}
}

FPAPinControlSectionInterface::FPAPinControlSectionInterface(UPAPinControlSection& InSection,
	const TSharedPtr<ISequencer>& InSequencer)
	: FSequencerSection(InSection)
	, PinSection(InSection)
	, Sequencer(InSequencer)
	, LastRange(InSection.GetRange())
	, bLastActive(InSection.IsActive())
{
}

void FPAPinControlSectionInterface::BuildSectionContextMenu(FMenuBuilder& MenuBuilder, const FGuid&)
{
	MenuBuilder.AddMenuEntry(
		LOCTEXT("PinTranslation", "Translation (X, Y, Z)"),
		LOCTEXT("PinTranslationTooltip", "Toggle pinning all translation axes."),
		FSlateIcon(),
		FUIAction(
			FExecuteAction::CreateLambda([this]
			{
				const bool bNewValue = !(PinSection.bTranslateX && PinSection.bTranslateY && PinSection.bTranslateZ);
				PinSection.SetAttributes(bNewValue, bNewValue, bNewValue,
					PinSection.bPitch, PinSection.bYaw, PinSection.bRoll);
				RefreshSequencer();
			}),
			FCanExecuteAction(),
			FIsActionChecked::CreateLambda([this]
			{
				return PinSection.bTranslateX && PinSection.bTranslateY && PinSection.bTranslateZ;
			})),
		NAME_None, EUserInterfaceActionType::ToggleButton);

	MenuBuilder.AddMenuEntry(
		LOCTEXT("PinTranslateX", "Translate.X"), FText::GetEmpty(), FSlateIcon(),
		FUIAction(
			FExecuteAction::CreateLambda([this]
			{
				PinSection.SetAttributes(!PinSection.bTranslateX, PinSection.bTranslateY, PinSection.bTranslateZ,
					PinSection.bPitch, PinSection.bYaw, PinSection.bRoll);
				RefreshSequencer();
			}), FCanExecuteAction(), FIsActionChecked::CreateLambda([this] { return PinSection.bTranslateX; })),
		NAME_None, EUserInterfaceActionType::ToggleButton);
	MenuBuilder.AddMenuEntry(
		LOCTEXT("PinTranslateY", "Translate.Y"), FText::GetEmpty(), FSlateIcon(),
		FUIAction(
			FExecuteAction::CreateLambda([this]
			{
				PinSection.SetAttributes(PinSection.bTranslateX, !PinSection.bTranslateY, PinSection.bTranslateZ,
					PinSection.bPitch, PinSection.bYaw, PinSection.bRoll);
				RefreshSequencer();
			}), FCanExecuteAction(), FIsActionChecked::CreateLambda([this] { return PinSection.bTranslateY; })),
		NAME_None, EUserInterfaceActionType::ToggleButton);
	MenuBuilder.AddMenuEntry(
		LOCTEXT("PinTranslateZ", "Translate.Z"), FText::GetEmpty(), FSlateIcon(),
		FUIAction(
			FExecuteAction::CreateLambda([this]
			{
				PinSection.SetAttributes(PinSection.bTranslateX, PinSection.bTranslateY, !PinSection.bTranslateZ,
					PinSection.bPitch, PinSection.bYaw, PinSection.bRoll);
				RefreshSequencer();
			}), FCanExecuteAction(), FIsActionChecked::CreateLambda([this] { return PinSection.bTranslateZ; })),
		NAME_None, EUserInterfaceActionType::ToggleButton);

	MenuBuilder.AddMenuEntry(
		LOCTEXT("PinRotation", "Rotation (Pitch, Yaw, Roll)"),
		LOCTEXT("PinRotationTooltip", "Toggle pinning all rotation axes."),
		FSlateIcon(),
		FUIAction(
			FExecuteAction::CreateLambda([this]
			{
				const bool bNewValue = !(PinSection.bPitch && PinSection.bYaw && PinSection.bRoll);
				PinSection.SetAttributes(PinSection.bTranslateX, PinSection.bTranslateY, PinSection.bTranslateZ,
					bNewValue, bNewValue, bNewValue);
				RefreshSequencer();
			}),
			FCanExecuteAction(),
			FIsActionChecked::CreateLambda([this]
			{
				return PinSection.bPitch && PinSection.bYaw && PinSection.bRoll;
			})),
		NAME_None, EUserInterfaceActionType::ToggleButton);

	MenuBuilder.AddMenuEntry(
		LOCTEXT("PinPitch", "Rotation.Pitch"), FText::GetEmpty(), FSlateIcon(),
		FUIAction(
			FExecuteAction::CreateLambda([this]
			{
				PinSection.SetAttributes(PinSection.bTranslateX, PinSection.bTranslateY, PinSection.bTranslateZ,
					!PinSection.bPitch, PinSection.bYaw, PinSection.bRoll);
				RefreshSequencer();
			}), FCanExecuteAction(), FIsActionChecked::CreateLambda([this] { return PinSection.bPitch; })),
		NAME_None, EUserInterfaceActionType::ToggleButton);
	MenuBuilder.AddMenuEntry(
		LOCTEXT("PinYaw", "Rotation.Yaw"), FText::GetEmpty(), FSlateIcon(),
		FUIAction(
			FExecuteAction::CreateLambda([this]
			{
				PinSection.SetAttributes(PinSection.bTranslateX, PinSection.bTranslateY, PinSection.bTranslateZ,
					PinSection.bPitch, !PinSection.bYaw, PinSection.bRoll);
				RefreshSequencer();
			}), FCanExecuteAction(), FIsActionChecked::CreateLambda([this] { return PinSection.bYaw; })),
		NAME_None, EUserInterfaceActionType::ToggleButton);
	MenuBuilder.AddMenuEntry(
		LOCTEXT("PinRoll", "Rotation.Roll"), FText::GetEmpty(), FSlateIcon(),
		FUIAction(
			FExecuteAction::CreateLambda([this]
			{
				PinSection.SetAttributes(PinSection.bTranslateX, PinSection.bTranslateY, PinSection.bTranslateZ,
					PinSection.bPitch, PinSection.bYaw, !PinSection.bRoll);
				RefreshSequencer();
			}), FCanExecuteAction(), FIsActionChecked::CreateLambda([this] { return PinSection.bRoll; })),
		NAME_None, EUserInterfaceActionType::ToggleButton);
}

FText FPAPinControlSectionInterface::GetSectionTitle() const
{
	return FText::FromString(FString::Printf(TEXT("%s [%s]"), *PinSection.ControlName.ToString(), *PinSection.GetPinnedAttributeNames()));
}

FText FPAPinControlSectionInterface::GetSectionToolTip() const
{
	return FText::FromString(FString::Printf(TEXT("Pin Control: %s\nPinned attributes: %s"),
		*PinSection.ControlName.ToString(), *PinSection.GetPinnedAttributeNames()));
}

void FPAPinControlSectionInterface::RebuildAfterRangeChange(const TRange<FFrameNumber>& PreviousRange)
{
	if (!PinSection.IsRangeAvailable(PinSection.GetRange()))
	{
		PinSection.SetRange(PreviousRange);
	}
	PinSection.RebuildPin();
	LastRange = PinSection.GetRange();
	if (const TSharedPtr<ISequencer> PinnedSequencer = Sequencer.Pin())
	{
		PinnedSequencer->NotifyMovieSceneDataChanged(EMovieSceneDataChangeType::TrackValueChanged);
	}
}

void FPAPinControlSectionInterface::Tick(const FGeometry& AllottedGeometry, const FGeometry& ClippedGeometry,
	const double CurrentTime, const float DeltaTime)
{
	FSequencerSection::Tick(AllottedGeometry, ClippedGeometry, CurrentTime, DeltaTime);
	const TRange<FFrameNumber> CurrentRange = PinSection.GetRange();
	const bool bCurrentActive = PinSection.IsActive();
	if (bCurrentActive != bLastActive)
	{
		if (bCurrentActive)
		{
			PinSection.RebuildPin();
		}
		else
		{
			PinSection.RestorePin();
		}
		bLastActive = bCurrentActive;
		LastRange = CurrentRange;
		bHasPendingRangeChange = false;
		RefreshSequencer();
	}
	else if (CurrentRange != LastRange || bHasPendingRangeChange)
	{
		PinSection.RestorePin();
		if (bHasPendingRangeChange && CurrentRange == PendingRange
			&& FSlateApplication::Get().GetPressedMouseButtons().IsEmpty())
		{
			RebuildAfterRangeChange(LastRange);
			bHasPendingRangeChange = false;
		}
		else
		{
			PendingRange = CurrentRange;
			bHasPendingRangeChange = true;
		}
	}
}

void FPAPinControlSectionInterface::RefreshSequencer()
{
	if (const TSharedPtr<ISequencer> PinnedSequencer = Sequencer.Pin())
	{
		PinnedSequencer->NotifyMovieSceneDataChanged(EMovieSceneDataChangeType::TrackValueChanged);
	}
}

void FPAPinControlSectionInterface::ResizeSection(const ESequencerSectionResizeMode ResizeMode,
	const FFrameNumber ResizeFrameNumber)
{
	const TRange<FFrameNumber> PreviousRange = PinSection.GetRange();
	FSequencerSection::ResizeSection(ResizeMode, ResizeFrameNumber);
	if (PinSection.GetRange() != PreviousRange)
	{
		PinSection.RestorePin();
	}
}

void FPAPinControlSectionInterface::SlipSection(const FFrameNumber SlipTime)
{
	const TRange<FFrameNumber> PreviousRange = PinSection.GetRange();
	FSequencerSection::SlipSection(SlipTime);
	if (PinSection.GetRange() != PreviousRange)
	{
		PinSection.RestorePin();
	}
}

void FPAPinControlSectionInterface::DilateSection(const TRange<FFrameNumber>& NewRange, const float DilationFactor)
{
	const TRange<FFrameNumber> PreviousRange = PinSection.GetRange();
	FSequencerSection::DilateSection(NewRange, DilationFactor);
	if (PinSection.GetRange() != PreviousRange)
	{
		PinSection.RestorePin();
	}
}

FPAPinControlTrackEditor::FPAPinControlTrackEditor(TSharedRef<ISequencer> InSequencer)
	: FMovieSceneTrackEditor(InSequencer)
{
}

bool FPAPinControlTrackEditor::SupportsType(const TSubclassOf<UMovieSceneTrack> TrackClass) const
{
	return TrackClass == UPAPinControlTrack::StaticClass();
}

void FPAPinControlTrackEditor::BuildAddTrackMenu(FMenuBuilder& MenuBuilder)
{
	MenuBuilder.AddMenuEntry(
		LOCTEXT("AddPinControlTrack", "Pin Control"),
		LOCTEXT("AddPinControlTrackTooltip", "Add a Pin Control track for Control Rig bindings."),
		FSlateIcon(),
		FUIAction(
			FExecuteAction::CreateSP(this, &FPAPinControlTrackEditor::AddPinControlTrack),
			FCanExecuteAction::CreateSP(this, &FPAPinControlTrackEditor::CanAddPinControlTrack)));
}

TSharedPtr<SWidget> FPAPinControlTrackEditor::BuildOutlinerEditWidget(const FGuid& ObjectBinding,
	UMovieSceneTrack* Track, const FBuildEditWidgetParams& Params)
{
	UPAPinControlTrack* PinTrack = Cast<UPAPinControlTrack>(Track);
	if (!PinTrack)
	{
		return nullptr;
	}

	return SNew(SHorizontalBox)
		+ SHorizontalBox::Slot().AutoWidth()
		[
			SNew(SButton)
			.ButtonStyle(FAppStyle::Get(), "HoverHintOnly")
			.ContentPadding(2.0f)
			.ToolTipText(LOCTEXT("AddTranslationPinTooltip", "Add a translation-only pin section for the selected controls."))
			.IsEnabled_Lambda([this, ObjectBinding, PinTrack]
			{
				return CanAddPinControlSection(ObjectBinding, PinTrack);
			})
			.OnClicked_Lambda([this, ObjectBinding, PinTrack, TrackInsertRowIndex = Params.TrackInsertRowIndex]
			{
				AddPinControlSection(ObjectBinding, PinTrack, true, false, TrackInsertRowIndex);
				return FReply::Handled();
			})
			[
				SNew(STextBlock).Text(LOCTEXT("AddTranslationPinLabel", "T"))
			]
		]
		+ SHorizontalBox::Slot().AutoWidth()
		[
			SNew(SButton)
			.ButtonStyle(FAppStyle::Get(), "HoverHintOnly")
			.ContentPadding(2.0f)
			.ToolTipText(LOCTEXT("AddRotationPinTooltip", "Add a rotation-only pin section for the selected controls."))
			.IsEnabled_Lambda([this, ObjectBinding, PinTrack]
			{
				return CanAddPinControlSection(ObjectBinding, PinTrack);
			})
			.OnClicked_Lambda([this, ObjectBinding, PinTrack, TrackInsertRowIndex = Params.TrackInsertRowIndex]
			{
				AddPinControlSection(ObjectBinding, PinTrack, false, true, TrackInsertRowIndex);
				return FReply::Handled();
			})
			[
				SNew(STextBlock).Text(LOCTEXT("AddRotationPinLabel", "R"))
			]
		]
		+ SHorizontalBox::Slot().AutoWidth()
		[
			SNew(SButton)
			.ButtonStyle(FAppStyle::Get(), "HoverHintOnly")
			.ContentPadding(2.0f)
			.ToolTipText(LOCTEXT("AddAllPinTooltip", "Add a pin section for all translation and rotation attributes."))
			.IsEnabled_Lambda([this, ObjectBinding, PinTrack]
			{
				return CanAddPinControlSection(ObjectBinding, PinTrack);
			})
			.OnClicked_Lambda([this, ObjectBinding, PinTrack, TrackInsertRowIndex = Params.TrackInsertRowIndex]
			{
				AddPinControlSection(ObjectBinding, PinTrack, true, true, TrackInsertRowIndex);
				return FReply::Handled();
			})
			[
				SNew(STextBlock).Text(LOCTEXT("AddAllPinLabel", "A"))
			]
		];
}

TSharedRef<ISequencerSection> FPAPinControlTrackEditor::MakeSectionInterface(
	UMovieSceneSection& SectionObject, UMovieSceneTrack&, FGuid)
{
	return MakeShared<FPAPinControlSectionInterface>(*CastChecked<UPAPinControlSection>(&SectionObject), GetSequencer());
}

bool FPAPinControlTrackEditor::CanAddPinControlTrack() const
{
	const TSharedPtr<ISequencer> Sequencer = GetSequencer();
	if (!Sequencer.IsValid())
	{
		return false;
	}
	ULevelSequence* Sequence = Cast<ULevelSequence>(Sequencer->GetFocusedMovieSceneSequence());
	UMovieScene* MovieScene = Sequence ? Sequence->GetMovieScene() : nullptr;
	if (!MovieScene)
	{
		return false;
	}

	for (const FControlRigSequencerBindingProxy& Binding : UControlRigSequencerEditorLibrary::GetControlRigs(Sequence))
	{
		if (!Binding.ControlRig || !Binding.Track)
		{
			continue;
		}

		FGuid BindingGuid;
		bool bHasPinTrack = false;
		for (const FMovieSceneBinding& MovieSceneBinding : static_cast<const UMovieScene*>(MovieScene)->GetBindings())
		{
			if (!MovieSceneBinding.GetTracks().Contains(Binding.Track))
			{
				continue;
			}
			BindingGuid = MovieSceneBinding.GetObjectGuid();
			for (UMovieSceneTrack* ExistingTrack : MovieSceneBinding.GetTracks())
			{
				if (Cast<UPAPinControlTrack>(ExistingTrack))
				{
					bHasPinTrack = true;
					break;
				}
			}
			break;
		}
		if (BindingGuid.IsValid() && !bHasPinTrack)
		{
			return true;
		}
	}
	return false;
}

void FPAPinControlTrackEditor::AddPinControlTrack()
{
	const TSharedPtr<ISequencer> Sequencer = GetSequencer();
	if (!Sequencer.IsValid())
	{
		return;
	}
	ULevelSequence* Sequence = Cast<ULevelSequence>(Sequencer->GetFocusedMovieSceneSequence());
	UMovieScene* MovieScene = Sequence ? Sequence->GetMovieScene() : nullptr;
	if (!MovieScene)
	{
		return;
	}

	const FScopedTransaction Transaction(LOCTEXT("AddPinControlTransaction", "Add Pin Control Track"));
	MovieScene->Modify();
	bool bAddedTrack = false;

	for (const FControlRigSequencerBindingProxy& Binding : UControlRigSequencerEditorLibrary::GetControlRigs(Sequence))
	{
		if (!Binding.ControlRig || !Binding.Track)
		{
			continue;
		}

		FGuid BindingGuid;
		bool bHasPinTrack = false;
		for (const FMovieSceneBinding& MovieSceneBinding : static_cast<const UMovieScene*>(MovieScene)->GetBindings())
		{
			if (!MovieSceneBinding.GetTracks().Contains(Binding.Track))
			{
				continue;
			}
			BindingGuid = MovieSceneBinding.GetObjectGuid();
			for (UMovieSceneTrack* ExistingTrack : MovieSceneBinding.GetTracks())
			{
				if (Cast<UPAPinControlTrack>(ExistingTrack))
				{
					bHasPinTrack = true;
					break;
				}
			}
			break;
		}
		if (!BindingGuid.IsValid() || bHasPinTrack)
		{
			continue;
		}

		UPAPinControlTrack* PinTrack = Cast<UPAPinControlTrack>(AddTrack(MovieScene, BindingGuid,
			UPAPinControlTrack::StaticClass(), TEXT("PinControl")));
		if (PinTrack)
		{
			PinTrack->Modify();
			PinTrack->SetDisplayName(LOCTEXT("PinControlTrackName", "Pin Control"));
			bAddedTrack = true;
		}
	}

	if (bAddedTrack)
	{
		Sequencer->NotifyMovieSceneDataChanged(EMovieSceneDataChangeType::MovieSceneStructureItemAdded);
	}
}

bool FPAPinControlTrackEditor::CanAddPinControlSection(const FGuid& ObjectBinding,
	const UPAPinControlTrack* PinTrack) const
{
	if (!PinTrack)
	{
		return false;
	}
	const TSharedPtr<ISequencer> Sequencer = GetSequencer();
	if (!Sequencer.IsValid())
	{
		return false;
	}
	ULevelSequence* Sequence = Cast<ULevelSequence>(Sequencer->GetFocusedMovieSceneSequence());
	UMovieScene* MovieScene = Sequence ? Sequence->GetMovieScene() : nullptr;
	if (!MovieScene)
	{
		return false;
	}

	for (const FMovieSceneBinding& MovieSceneBinding : static_cast<const UMovieScene*>(MovieScene)->GetBindings())
	{
		if (MovieSceneBinding.GetObjectGuid() != ObjectBinding)
		{
			continue;
		}
		for (const FControlRigSequencerBindingProxy& Binding : UControlRigSequencerEditorLibrary::GetControlRigs(Sequence))
		{
			if (Binding.ControlRig && Binding.Track && MovieSceneBinding.GetTracks().Contains(Binding.Track)
				&& !UControlRigSequencerEditorLibrary::GetSelectedControlRigControls(Binding.ControlRig).IsEmpty())
			{
				return true;
			}
		}
	}
	return false;
}

void FPAPinControlTrackEditor::AddPinControlSection(const FGuid& ObjectBinding, UPAPinControlTrack* PinTrack,
	const bool bPinTranslation, const bool bPinRotation, const int32 TrackInsertRowIndex)
{
	const TSharedPtr<ISequencer> Sequencer = GetSequencer();
	if (!Sequencer.IsValid() || !PinTrack)
	{
		return;
	}
	ULevelSequence* Sequence = Cast<ULevelSequence>(Sequencer->GetFocusedMovieSceneSequence());
	UMovieScene* MovieScene = Sequence ? Sequence->GetMovieScene() : nullptr;
	if (!MovieScene || PinTrack->GetTypedOuter<UMovieScene>() != MovieScene)
	{
		return;
	}

	const FScopedTransaction Transaction(LOCTEXT("AddPinControlSectionTransaction", "Add Pin Control Sections"));
	MovieScene->Modify();
	const FFrameRate TickRate = MovieScene->GetTickResolution();
	const FFrameRate DisplayRate = MovieScene->GetDisplayRate();
	const FFrameNumber CurrentDisplayFrame = FFrameRate::TransformTime(
		Sequencer->GetLocalTime().Time, Sequencer->GetLocalTime().Rate, DisplayRate).RoundToFrame();
	const FFrameNumber StartTick = FFrameRate::TransformTime(FFrameTime(CurrentDisplayFrame), DisplayRate, TickRate).RoundToFrame();
	FFrameNumber EndTick = FFrameRate::TransformTime(FFrameTime(CurrentDisplayFrame + 1), DisplayRate, TickRate).RoundToFrame();
	if (EndTick <= StartTick)
	{
		EndTick = StartTick + 1;
	}
	const TRange<FFrameNumber> InitialRange(StartTick, EndTick);
	bool bAddedSection = false;

	for (const FMovieSceneBinding& MovieSceneBinding : static_cast<const UMovieScene*>(MovieScene)->GetBindings())
	{
		if (MovieSceneBinding.GetObjectGuid() != ObjectBinding)
		{
			continue;
		}

		for (const FControlRigSequencerBindingProxy& Binding : UControlRigSequencerEditorLibrary::GetControlRigs(Sequence))
		{
			if (!Binding.ControlRig || !Binding.Track || !MovieSceneBinding.GetTracks().Contains(Binding.Track))
			{
				continue;
			}

			const TArray<FName> SelectedControls = UControlRigSequencerEditorLibrary::GetSelectedControlRigControls(Binding.ControlRig);
			for (const FName ControlName : SelectedControls)
			{
				FRigControlElement* Control = Binding.ControlRig->FindControl(ControlName);
				if (!Control)
				{
					continue;
				}

				const FControlSettingsTopology& ControlSettings = Binding.ControlRig->GetHierarchy()->GetControlSettingsTopology(Control);
				const ERigControlType ControlType = ControlSettings.ControlType;
				if (!IsTransformRigControl(ControlType) && ControlType != ERigControlType::Position && ControlType != ERigControlType::Rotator)
				{
					continue;
				}

				UPAPinControlSection* PinSection = Cast<UPAPinControlSection>(PinTrack->CreateNewSection());
				if (!PinSection)
				{
					continue;
				}
				PinSection->ControlName = ControlName;
				PinSection->ControlRigTrack = Binding.Track;
				PinSection->ControlType = static_cast<int32>(ControlType);
				PinSection->SetRange(InitialRange);
				if (!PinSection->IsRangeAvailable(InitialRange))
				{
					continue;
				}

				const TArray<FFrameNumber> SampleFrames{CurrentDisplayFrame};
				const TArray<FTransform> Samples = UControlRigSequencerEditorLibrary::GetControlRigWorldTransforms(
					Sequence, Binding.ControlRig, ControlName, SampleFrames);
				if (Samples.IsEmpty())
				{
					continue;
				}

				PinSection->PinnedTranslation = Samples[0].GetTranslation();
				PinSection->PinnedRotation = Samples[0].Rotator();
				const bool bSupportsTranslation = IsTransformRigControl(ControlType) || ControlType == ERigControlType::Position;
				const bool bSupportsRotation = IsTransformRigControl(ControlType) || ControlType == ERigControlType::Rotator;
				const bool bPinControlTranslation = bPinTranslation && bSupportsTranslation;
				const bool bPinControlRotation = bPinRotation && bSupportsRotation;
				if (!bPinControlTranslation && !bPinControlRotation)
				{
					continue;
				}

				PinSection->bTranslateX = bPinControlTranslation;
				PinSection->bTranslateY = PinSection->bTranslateX;
				PinSection->bTranslateZ = PinSection->bTranslateX;
				PinSection->bPitch = bPinControlRotation;
				PinSection->bYaw = PinSection->bPitch;
				PinSection->bRoll = PinSection->bPitch;
				PinSection->SetRowIndex(TrackInsertRowIndex);
				PinTrack->Modify();
				PinTrack->AddSection(*PinSection);
				PinSection->Modify();
				PinSection->RebuildPin();
				bAddedSection = true;
			}
		}
	}

	if (bAddedSection)
	{
		Sequencer->NotifyMovieSceneDataChanged(EMovieSceneDataChangeType::MovieSceneStructureItemAdded);
	}
}

#undef LOCTEXT_NAMESPACE