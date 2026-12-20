#include "MotionTrailSmoothingModule.h"

#include "Editor.h"
#include "EditorWorldExtension.h"
#include "Framework/Application/SlateApplication.h"
#include "Framework/MultiBox/MultiBoxBuilder.h"
#include "ISequencerModule.h"
#include "ISequencer.h"
#include "MotionTrailSession.h"
#include "MotionTrailViewportExtension.h"
#include "Modules/ModuleManager.h"
#include "Styling/AppStyle.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Input/SCheckBox.h"
#include "Widgets/Input/SNumericEntryBox.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/Text/STextBlock.h"
#include "Widgets/SWindow.h"

#define LOCTEXT_NAMESPACE "MotionTrailSmoothing"

namespace
{
	class FMotionTrailSmoothingEditorExtension
	{
	public:
		void Startup()
		{
			Session = MakeShared<MotionTrailSmoothing::FSession>();
			UndoHandle = FEditorDelegates::PostUndoRedo.AddLambda([this]
			{
				if (Session && !Session->Frames.IsEmpty())
				{
					Session->bNeedsRecapture = true;
					Session->StrokeStatus = TEXT(
						"Animation was undone or redone. Reset any pending preview and capture again.");
				}
			});
			ISequencerModule& SequencerModule = FModuleManager::LoadModuleChecked<ISequencerModule>("Sequencer");
			ToolbarExtender = MakeShared<FExtender>();
			ToolbarExtender->AddToolBarExtension("SimpleView", EExtensionHook::After, nullptr,
			                                     FToolBarExtensionDelegate::CreateRaw(
				                                     this, &FMotionTrailSmoothingEditorExtension::AddToolbar));
			SequencerModule.GetToolBarExtensibilityManager()->AddExtender(ToolbarExtender);
		}

		void Shutdown()
		{
			StopPreview();
			FEditorDelegates::PostUndoRedo.Remove(UndoHandle);
			if (Window.IsValid())
			{
				Window.Pin()->SetOnWindowClosed(FOnWindowClosed());
				Window.Pin()->RequestDestroyWindow();
				Window.Reset();
			}
			if (ISequencerModule* SequencerModule = FModuleManager::GetModulePtr<ISequencerModule>("Sequencer"))
			{
				SequencerModule->GetToolBarExtensibilityManager()->RemoveExtender(ToolbarExtender);
			}
			ToolbarExtender.Reset();
			Session.Reset();
		}

	private:
		void AddToolbar(FToolBarBuilder& Builder)
		{
			Builder.AddToolBarButton(
				FUIAction(FExecuteAction::CreateRaw(this, &FMotionTrailSmoothingEditorExtension::OpenWindow)),
				NAME_None, LOCTEXT("Toolbar", "Trail Brush"),
				LOCTEXT("ToolbarTip", "Open the motion trail brush."),
				FSlateIcon(FAppStyle::GetAppStyleSetName(), "Icons.Edit"));
		}

		void StopPreview()
		{
			if (TSharedPtr<ISequencer> CurrentSequencer = ObservedSequencer.Pin())
			{
				CurrentSequencer->OnMovieSceneDataChanged().Remove(DataChangedHandle);
			}
			ObservedSequencer.Reset();
			DataChangedHandle.Reset();
			if (Collection.IsValid() && Extension.IsValid())
			{
				Extension->SetSession(nullptr);
				Collection->RemoveExtension(Extension.Get());
			}
			Extension.Reset();
			Collection.Reset();
		}

		bool StartPreview()
		{
			UWorld* World = GEditor ? GEditor->GetEditorWorldContext().World() : nullptr;
			if (!World || !GEditor->GetEditorWorldExtensionsManager())
			{
				Status = TEXT("No editor world is available.");
				return false;
			}
			StopPreview();
			UEditorWorldExtensionCollection* NewCollection = GEditor->GetEditorWorldExtensionsManager()->
			                                                          GetEditorWorldExtensions(World);
			UMotionTrailViewportExtension* NewExtension = NewCollection
				                                              ? Cast<UMotionTrailViewportExtension>(
					                                              NewCollection->AddExtension(
						                                              UMotionTrailViewportExtension::StaticClass()))
				                                              : nullptr;
			if (!NewExtension)
			{
				Status = TEXT("Could not start the viewport preview.");
				return false;
			}
			Collection = NewCollection;
			Extension = NewExtension;
			NewExtension->SetSession(Session);
			if (TSharedPtr<ISequencer> CurrentSequencer = Session->Sequencer.Pin())
			{
				ObservedSequencer = CurrentSequencer;
				DataChangedHandle = CurrentSequencer->OnMovieSceneDataChanged().AddLambda(
					[this](EMovieSceneDataChangeType Change)
					{
						if (Session && !Session->bApplying && Change != EMovieSceneDataChangeType::RefreshTree)
						{
							Session->bNeedsRecapture = true;
							Session->StrokeStatus = TEXT(
								"The sequence changed. Reset any pending preview and capture again before painting.");
						}
					});
			}
			return true;
		}

		FReply Capture()
		{
			Session->StrokeStatus.Reset();
			FString Error;
			if (!Session->Capture(Error))
			{
				Status = Error;
				return FReply::Handled();
			}
			if (!StartPreview())
			{
				return FReply::Handled();
			}
			Status = FString::Printf(
				TEXT(
					"Previewing %s. Drag to smudge, Shift-drag to smooth, Ctrl-middle-drag to offset. Escape cancels."),
				*Session->ControlName.ToString());
			return FReply::Handled();
		}

		FReply ApplyPreview()
		{
			FString Error;
			if (Session->Apply(Error))
			{
				Session->StrokeStatus = TEXT("Preview applied to the Motion Trail Brush layer.");
			}
			else
			{
				Session->StrokeStatus = Error;
			}
			return FReply::Handled();
		}

		FReply CaptureHelper()
		{
			Session->StrokeStatus.Reset();
			FString Error;
			if (!Session->CaptureHelper(Error))
			{
				Status = Error;
			}
			else
			{
				Status = FString::Printf(
					TEXT("Using %s for translation. Both controls must remain selected."),
					*Session->HelperName.ToString());
			}
			return FReply::Handled();
		}

		FReply ShowNativeTrail()
		{
			FString Error;
			if (!Session->ShowNativeTrail(Error))
			{
				Session->StrokeStatus = Error;
			}
			else
			{
				Session->StrokeStatus = TEXT("Pinned the native motion trail and synchronized its offset.");
			}
			return FReply::Handled();
		}

		FReply AdoptLegacyLayer()
		{
			FString Error;
			if (!Session->AdoptLegacyLayer(Error))
			{
				Session->StrokeStatus = Error;
			}
			else
			{
				Session->StrokeStatus = TEXT("Existing Motion Trail Brush layer adopted.");
			}
			return FReply::Handled();
		}

		TSharedRef<SWidget> NumberField(const FText& Label, TFunction<double()> GetValue,
		                                TFunction<void(double)> SetValue, double Minimum, double Maximum,
		                                bool bRequiresCleanPreview = false)
		{
			return SNew(SHorizontalBox)
				.IsEnabled_Lambda(
					[this, bRequiresCleanPreview] { return !bRequiresCleanPreview || !Session->HasChanges(); })
				+ SHorizontalBox::Slot().FillWidth(1).VAlign(VAlign_Center)
				[
					SNew(STextBlock).Text(Label)
				]
				+ SHorizontalBox::Slot().FillWidth(1)
				[
					SNew(SNumericEntryBox<double>)
					.Value_Lambda([GetValue]() -> TOptional<double> { return GetValue(); })
					.OnValueChanged_Lambda([SetValue](double Value) { SetValue(Value); })
					.MinValue(Minimum)
					.MaxValue(Maximum)
				];
		}

		void OpenWindow()
		{
			if (Window.IsValid())
			{
				Window.Pin()->BringToFront();
				return;
			}
			const TSharedRef<SWindow> NewWindow = SNew(SWindow)
				.Title(LOCTEXT("WindowTitle", "Motion Trail Brush"))
				.ClientSize(FVector2D(500, 650))
				.SupportsMaximize(false)
				.SupportsMinimize(false);
			Window = NewWindow;
			NewWindow->SetOnWindowClosed(FOnWindowClosed::CreateLambda([this](const TSharedRef<SWindow>&)
			{
				StopPreview();
				Window.Reset();
			}));
			NewWindow->SetContent(
				SNew(SBorder).Padding(12)
				[
					SNew(SVerticalBox)
					+ SVerticalBox::Slot().AutoHeight().Padding(0, 0, 0, 8)
					[
						SNew(STextBlock)
						.AutoWrapText(true)
						.Text(LOCTEXT("Instructions",
						              "Capture one Control Rig control. Drag the preview to smudge; Shift-drag to smooth; Ctrl-middle-drag to offset. Escape cancels the current gesture. Paint as many strokes as needed, then Apply preview. Animation and the native trail do not change until applied."))
					]
					+ SVerticalBox::Slot().AutoHeight().Padding(0, 2)
					[
						NumberField(LOCTEXT("OffsetX", "Offset X"), [this] { return Session->LocalOffset.X; },
						            [this](double Value)
						            {
							            Session->LocalOffset.X = Value;
							            Session->StrokeStatus = TEXT("Offset changed. Capture again before painting.");
						            }, -100000.0, 100000.0, true)
					]
					+ SVerticalBox::Slot().AutoHeight().Padding(0, 2)
					[
						NumberField(LOCTEXT("OffsetY", "Offset Y"), [this] { return Session->LocalOffset.Y; },
						            [this](double Value)
						            {
							            Session->LocalOffset.Y = Value;
							            Session->StrokeStatus = TEXT("Offset changed. Capture again before painting.");
						            }, -100000.0, 100000.0, true)
					]
					+ SVerticalBox::Slot().AutoHeight().Padding(0, 2)
					[
						NumberField(LOCTEXT("OffsetZ", "Offset Z"), [this] { return Session->LocalOffset.Z; },
						            [this](double Value)
						            {
							            Session->LocalOffset.Z = Value;
							            Session->StrokeStatus = TEXT("Offset changed. Capture again before painting.");
						            }, -100000.0, 100000.0, true)
					]
					+ SVerticalBox::Slot().AutoHeight().Padding(0, 2)
					[
						NumberField(LOCTEXT("Radius", "Brush radius (world units)"), [this] { return Session->Radius; },
						            [this](double Value) { Session->Radius = Value; }, 0.01, 100000.0)
					]
					+ SVerticalBox::Slot().AutoHeight().Padding(0, 2)
					[
						NumberField(
							LOCTEXT("InnerRadius", "Full influence radius"), [this] { return Session->InnerRadius; },
							[this](double Value) { Session->InnerRadius = Value; }, 0.0, 100000.0)
					]
					+ SVerticalBox::Slot().AutoHeight().Padding(0, 2)
					[
						NumberField(LOCTEXT("Strength", "Smooth strength"), [this] { return Session->Strength; },
						            [this](double Value) { Session->Strength = Value; }, 0.0, 1.0)
					]
					+ SVerticalBox::Slot().AutoHeight().Padding(0, 2)
					[
						NumberField(
							LOCTEXT("TrailThickness", "Visual Thickness of the Trail"), [this]
							{
								return Session->TrailThickness;
							},
							[this](double Value) { Session->TrailThickness = Value; }, 0.1, 50.0)
					]
					+ SVerticalBox::Slot().AutoHeight().Padding(0, 4)
					[
						SNew(SCheckBox)
						.IsChecked_Lambda([this]
						{
							return Session->bLoop ? ECheckBoxState::Checked : ECheckBoxState::Unchecked;
						})
						.OnCheckStateChanged_Lambda([this](ECheckBoxState State)
						{
							Session->bLoop = State == ECheckBoxState::Checked;
						})
						[
							SNew(STextBlock).Text(LOCTEXT("Loop", "Loop (unique samples)"))
						]
					]
					+ SVerticalBox::Slot().AutoHeight().Padding(0, 4)
					[
						SNew(SHorizontalBox)
						+ SHorizontalBox::Slot().AutoWidth().Padding(0, 0, 16, 0)
						[
							SNew(SCheckBox)
							.IsChecked_Lambda([this]
							{
								return Session->bShowSpeedHeatmap ? ECheckBoxState::Checked : ECheckBoxState::Unchecked;
							})
							.OnCheckStateChanged_Lambda([this](ECheckBoxState State)
							{
								Session->bShowSpeedHeatmap = State == ECheckBoxState::Checked;
							})
							.ToolTipText(LOCTEXT("HeatmapTip",
							                     "Relative per-frame spacing: blue is slow, yellow is intermediate, red is fastest."))
							[
								SNew(STextBlock).Text(LOCTEXT("Heatmap", "Spacing heatmap"))
							]
						]
						+ SHorizontalBox::Slot().AutoWidth()
						[
							SNew(SCheckBox)
							.IsChecked_Lambda([this]
							{
								return Session->bShowFrameMarkers ? ECheckBoxState::Checked : ECheckBoxState::Unchecked;
							})
							.OnCheckStateChanged_Lambda([this](ECheckBoxState State)
							{
								Session->bShowFrameMarkers = State == ECheckBoxState::Checked;
							})
							[
								SNew(STextBlock).Text(LOCTEXT("FrameMarkers", "Frame markers"))
							]
						]
					]
					+ SVerticalBox::Slot().AutoHeight().Padding(0, 4)
					[
						SNew(SCheckBox)
						.IsChecked_Lambda([this]
						{
							return Session->SolveMode == MotionTrailSmoothing::ESolveMode::Rotation
								       ? ECheckBoxState::Checked
								       : ECheckBoxState::Unchecked;
						})
						.OnCheckStateChanged_Lambda([this](ECheckBoxState State)
						{
							Session->SolveMode = State == ECheckBoxState::Checked
								                     ? MotionTrailSmoothing::ESolveMode::Rotation
								                     : MotionTrailSmoothing::ESolveMode::Translation;
							Session->ConstrainPreview();
						})
						[
							SNew(STextBlock).Text(LOCTEXT("RotationSolve",
							                              "Solve rotation only (otherwise translation)"))
						]
					]
					+ SVerticalBox::Slot().AutoHeight().Padding(0, 5)
					[
						SNew(SHorizontalBox)
						+ SHorizontalBox::Slot().AutoWidth().Padding(0, 0, 8, 0)
						[
							SNew(SButton)
							.Text(LOCTEXT("Capture", "Capture"))
							.OnClicked_Raw(this, &FMotionTrailSmoothingEditorExtension::Capture)
						]
						+ SHorizontalBox::Slot().AutoWidth()
						[
							SNew(SButton)
							.Text(LOCTEXT("Reset", "Reset preview"))
							.OnClicked_Lambda([this]
							{
								Session->Points = Session->OriginalPoints;
								Session->StrokeStatus = Session->bNeedsRecapture
									                        ? TEXT("Preview reset. Capture again.")
									                        : TEXT("Pending preview discarded.");
								return FReply::Handled();
							})
						]
						+ SHorizontalBox::Slot().AutoWidth().Padding(8, 0, 0, 0)
						[
							SNew(SButton)
							.Text(LOCTEXT("NativeTrail", "Show native trail"))
							.ToolTipText(LOCTEXT("NativeTrailTip",
							                     "Pin the world-space native trail and set its offset to the brush offset."))
							.OnClicked_Raw(this, &FMotionTrailSmoothingEditorExtension::ShowNativeTrail)
						]
					]
					+ SVerticalBox::Slot().AutoHeight().Padding(0, 5)
					[
						SNew(SButton)
						.Text(LOCTEXT("ApplyPreview", "Apply preview"))
						.ToolTipText(LOCTEXT("ApplyPreviewTip",
						                     "Write all staged strokes as one undoable edit. This can temporarily block the editor."))
						.OnClicked_Raw(this, &FMotionTrailSmoothingEditorExtension::ApplyPreview)
					]
					+ SVerticalBox::Slot().AutoHeight().Padding(0, 5)
					[
						SNew(SHorizontalBox)
						+ SHorizontalBox::Slot().AutoWidth().Padding(0, 0, 8, 0)
						[
							SNew(SButton)
							.Text(LOCTEXT("CaptureHelper", "Capture selected translation helper"))
							.ToolTipText(LOCTEXT("CaptureHelperTip",
							                     "After capturing the trail, select only a translation control on the same rig and click here. The helper must move the trail control."))
							.OnClicked_Raw(this, &FMotionTrailSmoothingEditorExtension::CaptureHelper)
						]
						+ SHorizontalBox::Slot().AutoWidth()
						[
							SNew(SButton)
							.Text(LOCTEXT("ClearHelper", "Remove helper"))
							.IsEnabled_Lambda([this] { return !Session->HasChanges(); })
							.OnClicked_Lambda([this]
							{
								Session->ClearHelper();
								Session->StrokeStatus.Reset();
								Status = TEXT("Translation helper removed.");
								return FReply::Handled();
							})
						]
					]
					+ SVerticalBox::Slot().AutoHeight().Padding(0, 5)
					[
						SNew(SButton)
						.Text(LOCTEXT("AdoptLayer", "Adopt existing brush layer"))
						.ToolTipText(LOCTEXT("AdoptLayerTip",
						                     "Reuse a uniquely named additive Motion Trail Brush layer created by an earlier version."))
						.OnClicked_Raw(this, &FMotionTrailSmoothingEditorExtension::AdoptLegacyLayer)
					]
					+ SVerticalBox::Slot().AutoHeight().Padding(0, 8)
					[
						SNew(STextBlock)
						.AutoWrapText(true)
						.Text_Lambda([this]
						{
							return FText::FromString(Session->StrokeStatus.IsEmpty() ? Status : Session->StrokeStatus);
						})
					]
				]);
			FSlateApplication::Get().AddWindow(NewWindow);
			if (Session->HasPreview())
			{
				StartPreview();
			}
		}

		TSharedPtr<MotionTrailSmoothing::FSession> Session;
		TSharedPtr<FExtender> ToolbarExtender;
		TWeakPtr<SWindow> Window;
		TWeakObjectPtr<UEditorWorldExtensionCollection> Collection;
		TWeakObjectPtr<UMotionTrailViewportExtension> Extension;
		FDelegateHandle UndoHandle;
		TWeakPtr<ISequencer> ObservedSequencer;
		FDelegateHandle DataChangedHandle;
		FString Status = TEXT("Capture a control to begin.");
	};
}

namespace MotionTrailSmoothing
{
	namespace
	{
		TUniquePtr<FMotionTrailSmoothingEditorExtension> EditorExtension;
	}

	void StartupEditorExtension()
	{
		if (!EditorExtension)
		{
			EditorExtension = MakeUnique<FMotionTrailSmoothingEditorExtension>();
			EditorExtension->Startup();
		}
	}

	void ShutdownEditorExtension()
	{
		if (EditorExtension)
		{
			EditorExtension->Shutdown();
			EditorExtension.Reset();
		}
	}
}

#undef LOCTEXT_NAMESPACE
