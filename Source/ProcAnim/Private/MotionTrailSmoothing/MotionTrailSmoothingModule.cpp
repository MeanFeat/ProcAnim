#include "MotionTrailSmoothingModule.h"

#include "Editor.h"
#include "EditorModeManager.h"
#include "EditorWorldExtension.h"
#include "Framework/Docking/TabManager.h"
#include "Framework/MultiBox/MultiBoxBuilder.h"
#include "Framework/Commands/UICommandList.h"
#include "InteractiveToolManager.h"
#include "ISequencerModule.h"
#include "ISequencer.h"
#include "LevelEditor.h"
#include "SLevelViewport.h"
#include "MotionTrailSession.h"
#include "MotionTrailViewportExtension.h"
#include "Modules/ModuleManager.h"
#include "SequencerCommands.h"
#include "WorkspaceMenuStructure.h"
#include "Styling/AppStyle.h"
#include "Tools/EdModeInteractiveToolsContext.h"
#include "WorkspaceMenuStructureModule.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Input/SCheckBox.h"
#include "Widgets/Input/SComboBox.h"
#include "Widgets/Input/SNumericEntryBox.h"
#include "Widgets/Docking/SDockTab.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/Text/STextBlock.h"

#define LOCTEXT_NAMESPACE "MotionTrailSmoothing"

namespace
{
	const FName MotionTrailTabId(TEXT("MotionTrailSmoothing"));

	FText FalloffProfileText(MotionTrailSmoothing::EFalloffProfile Profile)
	{
		switch (Profile)
		{
		case MotionTrailSmoothing::EFalloffProfile::Linear:
			return LOCTEXT("LinearFalloff", "Linear");
		case MotionTrailSmoothing::EFalloffProfile::Absolute:
			return LOCTEXT("AbsoluteFalloff", "Absolute");
		case MotionTrailSmoothing::EFalloffProfile::Gaussian:
		default:
			return LOCTEXT("GaussianFalloff", "Gaussian");
		}
	}

	FText HeatmapModeText(MotionTrailSmoothing::ESpacingHeatmap Mode)
	{
		switch (Mode)
		{
		case MotionTrailSmoothing::ESpacingHeatmap::Off:
			return LOCTEXT("HeatmapOff", "Off");
		case MotionTrailSmoothing::ESpacingHeatmap::Neighbors:
			return LOCTEXT("HeatmapNeighbors", "Local spacing");
		case MotionTrailSmoothing::ESpacingHeatmap::DotProduct:
			return LOCTEXT("HeatmapDotProduct", "Curve direction");
		case MotionTrailSmoothing::ESpacingHeatmap::Global:
		default:
			return LOCTEXT("HeatmapGlobal", "Global spacing");
		}
	}

	class FMotionTrailSmoothingEditorExtension
	{
	public:
		void Startup()
		{
			Session = MakeShared<MotionTrailSmoothing::FSession>();
			FalloffOptions.Add(MakeShared<MotionTrailSmoothing::EFalloffProfile>(
				MotionTrailSmoothing::EFalloffProfile::Gaussian));
			FalloffOptions.Add(MakeShared<MotionTrailSmoothing::EFalloffProfile>(
				MotionTrailSmoothing::EFalloffProfile::Linear));
			FalloffOptions.Add(MakeShared<MotionTrailSmoothing::EFalloffProfile>(
				MotionTrailSmoothing::EFalloffProfile::Absolute));
			HeatmapOptions.Add(MakeShared<MotionTrailSmoothing::ESpacingHeatmap>(
				MotionTrailSmoothing::ESpacingHeatmap::Off));
			HeatmapOptions.Add(MakeShared<MotionTrailSmoothing::ESpacingHeatmap>(
				MotionTrailSmoothing::ESpacingHeatmap::Global));
			HeatmapOptions.Add(MakeShared<MotionTrailSmoothing::ESpacingHeatmap>(
				MotionTrailSmoothing::ESpacingHeatmap::Neighbors));
			HeatmapOptions.Add(MakeShared<MotionTrailSmoothing::ESpacingHeatmap>(
				MotionTrailSmoothing::ESpacingHeatmap::DotProduct));
			UndoHandle = FEditorDelegates::PostUndoRedo.AddLambda([this]
			{
				if (Session && !Session->Frames.IsEmpty())
				{
					Session->bNeedsRecapture = true;
					Session->StrokeStatus = TEXT(
						"Animation was undone or redone. Reset any pending preview and capture again.");
				}
			});
			FGlobalTabmanager::Get()->RegisterNomadTabSpawner(MotionTrailTabId,
				FOnSpawnTab::CreateRaw(this, &FMotionTrailSmoothingEditorExtension::SpawnTab))
				.SetDisplayName(LOCTEXT("TabDisplayName", "Motion Trail Brush"))
				.SetTooltipText(LOCTEXT("TabTooltip", "Edit a staged motion-trail preview."))
				.SetGroup(WorkspaceMenu::GetMenuStructure().GetLevelEditorCategory());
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
			if (TSharedPtr<SDockTab> ExistingTab = Tab.Pin())
			{
				ExistingTab->RequestCloseTab();
			}
			Tab.Reset();
			FGlobalTabmanager::Get()->UnregisterNomadTabSpawner(MotionTrailTabId);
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
				FUIAction(FExecuteAction::CreateLambda([]
				{
					FGlobalTabmanager::Get()->TryInvokeTab(MotionTrailTabId);
				})),
				NAME_None, LOCTEXT("Toolbar", "Trail Brush"),
				LOCTEXT("ToolbarTip", "Open the dockable motion trail brush."),
				FSlateIcon(FAppStyle::GetAppStyleSetName(), "Icons.Edit"));
		}

		void StopPreview()
		{
			RestoreSequencerPlayActions();
			if (TSharedPtr<ISequencer> CurrentSequencer = ObservedSequencer.Pin())
			{
				CurrentSequencer->OnMovieSceneDataChanged().Remove(DataChangedHandle);
				CurrentSequencer->OnGlobalTimeChanged().Remove(TimeChangedHandle);
			}
			ObservedSequencer.Reset();
			DataChangedHandle.Reset();
			TimeChangedHandle.Reset();
			if (ObservedToolManager.IsValid())
			{
				ObservedToolManager->OnToolStarted.Remove(ToolStartedHandle);
			}
			ObservedToolManager.Reset();
			ToolStartedHandle.Reset();
			if (ObservedModeTools && ObservedLevelViewport.IsValid() && ModeChangedHandle.IsValid())
			{
				ObservedModeTools->OnEditorModeIDChanged().Remove(ModeChangedHandle);
			}
			ObservedModeTools = nullptr;
			ObservedLevelViewport.Reset();
			ModeChangedHandle.Reset();
			if (Collection.IsValid() && Extension.IsValid())
			{
				Extension->SetSession(nullptr);
				Collection->RemoveExtension(Extension.Get());
			}
			Extension.Reset();
			Collection.Reset();
		}

		void CancelActiveGesture()
		{
			if (Extension.IsValid())
			{
				Extension->CancelGesture();
			}
		}

		struct FSequencerActionRestore
		{
			TWeakPtr<FUICommandList> CommandList;
			TSharedPtr<const FUICommandInfo> Command;
			FUIAction Action;
		};

		void HookSequencerPlayCommand(const TSharedPtr<FUICommandList>& CommandList,
			const TSharedPtr<const FUICommandInfo>& Command, const TWeakPtr<ISequencer>& WeakSequencer)
		{
			if (!CommandList.IsValid() || !Command.IsValid() || !CommandList->IsActionMapped(Command))
			{
				return;
			}
			const FUIAction* ExistingAction = CommandList->GetActionForCommand(Command);
			if (!ExistingAction)
			{
				return;
			}
			FUIAction OriginalAction = *ExistingAction;
			FUIAction WrappedAction = OriginalAction;
			WrappedAction.ExecuteAction = FExecuteAction::CreateLambda([this, OriginalAction, WeakSequencer]
			{
				if (const TSharedPtr<ISequencer> CurrentSequencer = WeakSequencer.Pin();
					CurrentSequencer && CurrentSequencer->GetPlaybackStatus() != EMovieScenePlayerStatus::Playing)
				{
					ApplyPendingPreview();
				}
				OriginalAction.ExecuteAction.ExecuteIfBound();
			});
			CommandList->MapAction(Command, WrappedAction);
			FSequencerActionRestore& Restore = PlaybackActionRestores.AddDefaulted_GetRef();
			Restore.CommandList = CommandList;
			Restore.Command = Command;
			Restore.Action = MoveTemp(OriginalAction);
		}

		void HookSequencerPlayCommands(const TSharedPtr<ISequencer>& CurrentSequencer)
		{
			if (!CurrentSequencer.IsValid())
			{
				return;
			}
			const ESequencerCommandBindings BindingTypes[] = {
				ESequencerCommandBindings::Sequencer,
				ESequencerCommandBindings::Shared,
				ESequencerCommandBindings::CurveEditor
			};
			TArray<TSharedPtr<FUICommandList>> CommandLists;
			for (const ESequencerCommandBindings BindingType : BindingTypes)
			{
				TSharedPtr<FUICommandList> CommandList = CurrentSequencer->GetCommandBindings(BindingType);
				if (CommandList.IsValid() && !CommandLists.Contains(CommandList))
				{
					CommandLists.Add(MoveTemp(CommandList));
				}
			}
			const FSequencerCommands& Commands = FSequencerCommands::Get();
			const TWeakPtr<ISequencer> WeakSequencer = CurrentSequencer;
			for (const TSharedPtr<FUICommandList>& CommandList : CommandLists)
			{
				HookSequencerPlayCommand(CommandList, Commands.TogglePlay, WeakSequencer);
				HookSequencerPlayCommand(CommandList, Commands.TogglePlayViewport, WeakSequencer);
				HookSequencerPlayCommand(CommandList, Commands.PlayForward, WeakSequencer);
				HookSequencerPlayCommand(CommandList, Commands.ShuttleForward, WeakSequencer);
				HookSequencerPlayCommand(CommandList, Commands.ShuttleBackward, WeakSequencer);
			}
		}

		void RestoreSequencerPlayActions()
		{
			for (FSequencerActionRestore& Restore : PlaybackActionRestores)
			{
				if (const TSharedPtr<FUICommandList> CommandList = Restore.CommandList.Pin())
				{
					CommandList->MapAction(Restore.Command, Restore.Action);
				}
			}
			PlaybackActionRestores.Reset();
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
			NewExtension->SetOnExitBrushMode(FSimpleDelegate::CreateRaw(
				this, &FMotionTrailSmoothingEditorExtension::StopPreview));
			if (FLevelEditorModule* LevelEditorModule = FModuleManager::GetModulePtr<FLevelEditorModule>("LevelEditor"))
			{
				ObservedLevelViewport = LevelEditorModule->GetFirstActiveLevelViewport();
			}
			if (const TSharedPtr<SLevelViewport> ActiveViewport = ObservedLevelViewport.Pin())
			{
				ObservedModeTools = ActiveViewport->GetLevelViewportClient().GetModeTools();
			}
			if (ObservedModeTools)
			{
				ModeChangedHandle = ObservedModeTools->OnEditorModeIDChanged().AddLambda(
					[this](const FEditorModeID&, bool)
					{
						StopPreview();
					});
				if (UModeManagerInteractiveToolsContext* ToolsContext = ObservedModeTools->GetInteractiveToolsContext())
				{
					ObservedToolManager = ToolsContext->ToolManager;
					if (ObservedToolManager.IsValid())
					{
						ToolStartedHandle = ObservedToolManager->OnToolStarted.AddLambda(
							[this](UInteractiveToolManager*, UInteractiveTool*)
							{
								StopPreview();
							});
					}
				}
			}
			if (TSharedPtr<ISequencer> CurrentSequencer = Session->Sequencer.Pin())
			{
				ObservedSequencer = CurrentSequencer;
				HookSequencerPlayCommands(CurrentSequencer);
				TimeChangedHandle = CurrentSequencer->OnGlobalTimeChanged().AddLambda([this]
				{
					if (const TSharedPtr<ISequencer> Sequencer = ObservedSequencer.Pin();
						Sequencer && Sequencer->GetPlaybackStatus() != EMovieScenePlayerStatus::Playing)
					{
						ApplyPendingPreview();
					}
				});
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

		void ApplyPendingPreview()
		{
			if (bAutoApplying || !Session)
			{
				return;
			}
			CancelActiveGesture();
			if (!Session->HasChanges())
			{
				return;
			}
			TGuardValue<bool> AutoApplyGuard(bAutoApplying, true);
			FString Error;
			if (Session->Apply(Error))
			{
				Session->StrokeStatus = TEXT("Pending preview applied to the Motion Trail Brush layer.");
			}
			else
			{
				Session->StrokeStatus = Error;
			}
		}

		FReply Capture()
		{
			CancelActiveGesture();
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
			CancelActiveGesture();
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

		TSharedPtr<MotionTrailSmoothing::EFalloffProfile> GetFalloffOption() const
		{
			for (const TSharedPtr<MotionTrailSmoothing::EFalloffProfile>& Option : FalloffOptions)
			{
				if (Option.IsValid() && *Option == Session->Falloff)
				{
					return Option;
				}
			}
			return nullptr;
		}

		TSharedPtr<MotionTrailSmoothing::ESpacingHeatmap> GetHeatmapOption() const
		{
			for (const TSharedPtr<MotionTrailSmoothing::ESpacingHeatmap>& Option : HeatmapOptions)
			{
				if (Option.IsValid() && *Option == Session->HeatmapMode)
				{
					return Option;
				}
			}
			return nullptr;
		}

		TSharedRef<SDockTab> SpawnTab(const FSpawnTabArgs&)
		{
			const TSharedRef<SDockTab> NewTab = SNew(SDockTab)
				.TabRole(ETabRole::NomadTab)
				.Label(LOCTEXT("WindowTitle", "Motion Trail Brush"))
				.OnTabClosed(SDockTab::FOnTabClosedCallback::CreateLambda([this](TSharedRef<SDockTab>)
				{
					StopPreview();
					Tab.Reset();
				}))
			[
				SNew(SBorder).Padding(12)
				[
					SNew(SVerticalBox)
					+ SVerticalBox::Slot().AutoHeight().Padding(0, 0, 0, 8)
					[
						SNew(STextBlock)
						.AutoWrapText(true)
						.Text(LOCTEXT("Instructions",
						              "Capture one Control Rig control. Drag the preview to smudge; Shift-drag to smooth; Ctrl-middle-drag to offset. Escape cancels the current gesture. Paint as many strokes as needed, then Apply preview. Animation does not change until applied."))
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
							LOCTEXT("InnerRadius", "Full influence radius"), [this] { return Session->InnerRadiusRatio; },
							[this](double Value) { Session->InnerRadiusRatio = Value; }, 0.0, 1.0)
					]
					+ SVerticalBox::Slot().AutoHeight().Padding(0, 2)
					[
						NumberField(LOCTEXT("Strength", "Smooth strength"), [this] { return Session->Strength; },
						            [this](double Value) { Session->Strength = Value; }, 0.0, 1.0)
					]
					+ SVerticalBox::Slot().AutoHeight().Padding(0, 2)
					[
						SNew(SHorizontalBox)
						+ SHorizontalBox::Slot().FillWidth(1).VAlign(VAlign_Center)
						[
							SNew(STextBlock).Text(LOCTEXT("Falloff", "Falloff profile"))
						]
						+ SHorizontalBox::Slot().FillWidth(1)
						[
							SNew(SComboBox<TSharedPtr<MotionTrailSmoothing::EFalloffProfile>>)
							.OptionsSource(&FalloffOptions)
							.InitiallySelectedItem(GetFalloffOption())
							.OnGenerateWidget_Lambda([](const TSharedPtr<MotionTrailSmoothing::EFalloffProfile>& Option)
							{
								return SNew(STextBlock).Text(FalloffProfileText(*Option));
							})
							.OnSelectionChanged_Lambda(
								[this](TSharedPtr<MotionTrailSmoothing::EFalloffProfile> Option, ESelectInfo::Type)
								{
									if (Option.IsValid())
									{
										Session->Falloff = *Option;
									}
								})
							[
								SNew(STextBlock).Text_Lambda([this]
								{
									return FalloffProfileText(Session->Falloff);
								})
							]
						]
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
						.ToolTipText(LOCTEXT("LoopTip",
						                     "Capture automatically enables looping when the first and last transforms match. You can override this setting manually; it is not recalculated until the next capture."))
						[
							SNew(STextBlock).Text(LOCTEXT("Loop", "Loop"))
						]
					]
					+ SVerticalBox::Slot().AutoHeight().Padding(0, 4)
					[
						SNew(SHorizontalBox)
						+ SHorizontalBox::Slot().AutoWidth().Padding(0, 0, 16, 0)
						[
							SNew(SComboBox<TSharedPtr<MotionTrailSmoothing::ESpacingHeatmap>>)
							.OptionsSource(&HeatmapOptions)
							.InitiallySelectedItem(GetHeatmapOption())
							.OnGenerateWidget_Lambda([](const TSharedPtr<MotionTrailSmoothing::ESpacingHeatmap>& Option)
							{
								return SNew(STextBlock).Text(HeatmapModeText(*Option));
							})
							.OnSelectionChanged_Lambda([this](TSharedPtr<MotionTrailSmoothing::ESpacingHeatmap> Option, ESelectInfo::Type)
							{
								if (Option.IsValid())
								{
									Session->HeatmapMode = *Option;
								}
							})
							.ToolTipText(LOCTEXT("HeatmapTip",
							                     "Choose global or local spacing, or highlight changes in curve direction."))
							[
								SNew(STextBlock).Text_Lambda([this]
								{
									return HeatmapModeText(Session->HeatmapMode);
								})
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
							.IsEnabled_Lambda([this] { return !Session->HasActiveStroke(); })
							.OnClicked_Raw(this, &FMotionTrailSmoothingEditorExtension::Capture)
						]
						+ SHorizontalBox::Slot().AutoWidth()
						[
							SNew(SButton)
							.Text(LOCTEXT("Reset", "Reset preview"))
							.OnClicked_Lambda([this]
							{
								CancelActiveGesture();
								Session->ResetPreview();
								Session->StrokeStatus = Session->bNeedsRecapture
									                        ? TEXT("Preview reset. Capture again.")
									                        : TEXT("Pending preview discarded.");
								return FReply::Handled();
							})
						]
					]
					+ SVerticalBox::Slot().AutoHeight().Padding(0, 5)
					[
						SNew(SButton)
						.Text(LOCTEXT("ApplyPreview", "Apply preview"))
						.IsEnabled_Lambda([this]
						{
							return Session->HasChanges() && !Session->HasActiveStroke();
						})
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
							.IsEnabled_Lambda([this]
							{
								return !Session->HasChanges() && !Session->HasActiveStroke();
							})
							.ToolTipText(LOCTEXT("CaptureHelperTip",
							                     "After capturing the trail, select only a translation control on the same rig and click here. The helper must move the trail control."))
							.OnClicked_Raw(this, &FMotionTrailSmoothingEditorExtension::CaptureHelper)
						]
						+ SHorizontalBox::Slot().AutoWidth()
						[
							SNew(SButton)
							.Text(LOCTEXT("ClearHelper", "Remove helper"))
							.IsEnabled_Lambda([this]
							{
								return !Session->HasChanges() && !Session->HasActiveStroke();
							})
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
						.IsEnabled_Lambda([this] { return !Session->HasActiveStroke(); })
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
				]
			];
			Tab = NewTab;
			if (Session->HasPreview())
			{
				StartPreview();
			}
			return NewTab;
		}

		TSharedPtr<MotionTrailSmoothing::FSession> Session;
		TSharedPtr<FExtender> ToolbarExtender;
		TWeakPtr<SDockTab> Tab;
		TArray<TSharedPtr<MotionTrailSmoothing::EFalloffProfile>> FalloffOptions;
		TArray<TSharedPtr<MotionTrailSmoothing::ESpacingHeatmap>> HeatmapOptions;
		TWeakObjectPtr<UEditorWorldExtensionCollection> Collection;
		TWeakObjectPtr<UMotionTrailViewportExtension> Extension;
		TWeakPtr<SLevelViewport> ObservedLevelViewport;
		TWeakObjectPtr<UInteractiveToolManager> ObservedToolManager;
		FEditorModeTools* ObservedModeTools = nullptr;
		FDelegateHandle UndoHandle;
		TWeakPtr<ISequencer> ObservedSequencer;
		FDelegateHandle DataChangedHandle;
		FDelegateHandle TimeChangedHandle;
		FDelegateHandle ToolStartedHandle;
		FDelegateHandle ModeChangedHandle;
		TArray<FSequencerActionRestore> PlaybackActionRestores;
		bool bAutoApplying = false;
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
