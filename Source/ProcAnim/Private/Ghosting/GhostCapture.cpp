#include "GhostCapture.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Editor.h"
#include "Engine/Selection.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/StaticMesh.h"
#include "Engine/StaticMeshActor.h"
#include "EngineUtils.h"
#include "ISequencer.h"
#include "LevelSequenceEditorBlueprintLibrary.h"
#include "Materials/Material.h"
#include "Materials/MaterialExpressionConstant.h"
#include "Materials/MaterialExpressionConstant3Vector.h"
#include "MeshDescription.h"
#include "MeshMergeModule.h"
#include "Misc/MessageDialog.h"
#include "MovieScene.h"
#include "MovieSceneSequence.h"
#include "PASettings.h"
#include "ProcAnim.h"
#include "Rendering/SkeletalMeshModel.h"
#include "Rendering/SkeletalMeshRenderData.h"
#include "ScopedTransaction.h"
#include "StaticMeshAttributes.h"

#define LOCTEXT_NAMESPACE "GhostCapture"

namespace
{
	void AddMeshes(UObject* Object, TSet<USkeletalMeshComponent*>& Meshes)
	{
		if (USkeletalMeshComponent* Component = Cast<USkeletalMeshComponent>(Object))
		{
			Meshes.Add(Component);
		}
		else if (const AActor* Actor = Cast<AActor>(Object))
		{
			TArray<USkeletalMeshComponent*> Components;
			Actor->GetComponents(Components);
			for (USkeletalMeshComponent* ActorComponent : Components)
			{
				if (ActorComponent->GetSkeletalMeshAsset() && ActorComponent->IsVisible())
				{
					Meshes.Add(ActorComponent);
				}
			}
		}
	}

	void ShowError(const FText& Message)
	{
		FMessageDialog::Open(EAppMsgType::Ok, Message);
	}
}

void Ghosting::Capture()
{
	const TSharedPtr<ISequencer> Sequencer = ULevelSequenceEditorBlueprintLibrary::GetCurrentSequencer();
	if (!Sequencer || !Sequencer->GetFocusedMovieSceneSequence())
	{
		ShowError(LOCTEXT("NoSequencer", "Open a Level Sequence in Sequencer first."));
		return;
	}
	if (Sequencer->GetPlaybackStatus() == EMovieScenePlayerStatus::Playing)
	{
		ShowError(LOCTEXT("Playing", "Stop playback before capturing a ghost."));
		return;
	}

	UMovieSceneSequence* Sequence = Sequencer->GetFocusedMovieSceneSequence();
	UMovieSceneSequence* RootSequence = Sequencer->GetRootMovieSceneSequence();
	UMovieScene* MovieScene = Sequence->GetMovieScene();
	UWorld* World = GEditor ? GEditor->GetEditorWorldContext().World() : nullptr;
	if (!RootSequence || !MovieScene || !World)
	{
		ShowError(LOCTEXT("InvalidSequence", "The current sequence or editor world is unavailable."));
		return;
	}
	const FQualifiedFrameTime LocalTime = Sequencer->GetLocalTime();
	const FFrameRate DisplayRate = MovieScene->GetDisplayRate();
	if (LocalTime.Rate.Numerator <= 0 || LocalTime.Rate.Denominator <= 0
		|| DisplayRate.Numerator <= 0 || DisplayRate.Denominator <= 0)
	{
		ShowError(LOCTEXT("InvalidRate", "The current sequence has an invalid frame rate."));
		return;
	}
	const int32 Frame = FFrameRate::TransformTime(LocalTime.Time, LocalTime.Rate, DisplayRate).RoundToFrame().Value;
	const FString FrameTagString = FString::Printf(TEXT("ProcAnimGhost:%s:%u:%s:%d/%d:%d"),
		*RootSequence->GetPathName(), Sequencer->GetFocusedTemplateID().GetInternalValue(),
		*Sequence->GetPathName(), DisplayRate.Numerator, DisplayRate.Denominator, Frame);
	if (FrameTagString.Len() >= NAME_SIZE)
	{
		ShowError(LOCTEXT("SequenceNameTooLong", "The sequence path is too long to identify this ghost frame."));
		return;
	}
	const FName FrameTag(*FrameTagString);
	TArray<AStaticMeshActor*> Ghosts;
	for (TActorIterator<AStaticMeshActor> It(World); It; ++It)
	{
		if (It->ActorHasTag(FrameTag))
		{
			Ghosts.Add(*It);
		}
	}
	if (!Ghosts.IsEmpty())
	{
		const FScopedTransaction Transaction(LOCTEXT("DeleteTransaction", "Delete Ghost"));
		bool bFailed = false;
		for (AStaticMeshActor* Ghost : Ghosts)
		{
			Ghost->Modify();
			GEditor->SelectActor(Ghost, false, false);
			bFailed |= !World->EditorDestroyActor(Ghost, true);
		}
		GEditor->NoteSelectionChange();
		if (bFailed)
		{
			ShowError(LOCTEXT("DeleteFailed", "Could not delete all ghosts at this frame."));
		}
		return;
	}

	TSet<USkeletalMeshComponent*> Meshes;
	TArray<FGuid> Bindings;
	Sequencer->GetSelectedObjects(Bindings);
	for (const FGuid& Binding : Bindings)
	{
		for (const TWeakObjectPtr<>& Object : Sequencer->FindObjectsInCurrentSequence(Binding))
		{
			AddMeshes(Object.Get(), Meshes);
		}
	}
	if (Meshes.IsEmpty() && GEditor)
	{
		for (FSelectionIterator It(*GEditor->GetSelectedActors()); It; ++It)
		{
			AddMeshes(*It, Meshes);
		}
	}
	if (Meshes.Num() != 1)
	{
		ShowError(LOCTEXT("SelectMesh", "Select exactly one visible skeletal mesh in Sequencer or the level."));
		return;
	}

	FText Error;
	USkeletalMeshComponent* Source = *Meshes.CreateConstIterator();
	if (Source->GetWorld() != World)
	{
		ShowError(LOCTEXT("WrongWorld", "Select a skeletal mesh in the current editor world."));
		return;
	}
	if (!CaptureMesh(Source, FrameTag, Error))
	{
		ShowError(Error);
	}
}

AStaticMeshActor* Ghosting::CaptureMesh(USkeletalMeshComponent* Source, FName FrameTag, FText& Error)
{
	if (!Source)
	{
		Error = LOCTEXT("NoMesh", "Select a skeletal mesh to capture.");
		return nullptr;
	}
	USkeletalMesh* SkeletalMesh = Source->GetSkeletalMeshAsset();
	AActor* SourceActor = Source->GetOwner();
	const int32 LODIndex = FMath::Max(Source->ComputeMinLOD(), Source->GetPredictedLODLevel());
	if (!SkeletalMesh || !SourceActor || !Source->IsVisible() || !Source->IsRegistered()
		|| !Source->MeshObject || !SkeletalMesh->GetImportedModel()
		|| !SkeletalMesh->GetResourceForRendering()
		|| !SkeletalMesh->GetResourceForRendering()->LODRenderData.IsValidIndex(LODIndex)
		|| !SkeletalMesh->GetImportedModel()->LODModels.IsValidIndex(LODIndex)
		|| !SkeletalMesh->GetLODInfo(LODIndex) || !SourceActor->GetWorld()
		|| SourceActor->GetWorld()->WorldType != EWorldType::Editor)
	{
		Error = LOCTEXT("InvalidMesh", "The selected mesh cannot be captured in the editor.");
		return nullptr;
	}

	const FSkeletalMeshLODModel& LOD = SkeletalMesh->GetImportedModel()->LODModels[LODIndex];
	const FSkeletalMeshLODRenderData& RenderLOD = SkeletalMesh->GetResourceForRendering()->LODRenderData[LODIndex];
	if (LOD.NumVertices != RenderLOD.GetNumVertices())
	{
		Error = LOCTEXT("InvalidGeometry", "The selected mesh's source and render geometry do not match.");
		return nullptr;
	}
	for (int32 SectionIndex = 0; SectionIndex < LOD.Sections.Num(); ++SectionIndex)
	{
		const FSkelMeshSection& Section = LOD.Sections[SectionIndex];
		int32 MaterialIndex = Section.MaterialIndex;
		const TArray<int32>& MaterialMap = SkeletalMesh->GetLODInfo(LODIndex)->LODMaterialMap;
		if (MaterialMap.IsValidIndex(SectionIndex) && MaterialMap[SectionIndex] != INDEX_NONE)
		{
			MaterialIndex = MaterialMap[SectionIndex];
		}
		if (!SkeletalMesh->GetMaterials().IsValidIndex(MaterialIndex))
		{
			Error = LOCTEXT("InvalidMaterial", "The selected mesh has an invalid material section.");
			return nullptr;
		}
		if (!Source->IsMaterialSectionShown(Section.MaterialIndex, LODIndex))
		{
			Error = LOCTEXT("HiddenSection", "Capturing a mesh with hidden sections is not supported.");
			return nullptr;
		}
	}

	FMeshDescription Description;
	FStaticMeshAttributes Attributes(Description);
	Attributes.Register();
	IMeshMergeModule& MeshMerge = FModuleManager::LoadModuleChecked<IMeshMergeModule>("MeshMergeUtilities");
	MeshMerge.GetUtilities().RetrieveMeshDescription(Source, LODIndex, Description, false);
	if (Description.Polygons().Num() == 0)
	{
		Error = LOCTEXT("EmptyMesh", "The selected mesh has no geometry to capture.");
		return nullptr;
	}

	const FScopedTransaction Transaction(LOCTEXT("CaptureTransaction", "Capture Ghost"));
	SourceActor->GetLevel()->Modify();
	FActorSpawnParameters SpawnParameters;
	SpawnParameters.OverrideLevel = SourceActor->GetLevel();
	SpawnParameters.ObjectFlags |= RF_Transactional;
	AStaticMeshActor* Ghost = SourceActor->GetWorld()->SpawnActor<AStaticMeshActor>(
		AStaticMeshActor::StaticClass(), Source->GetComponentTransform(), SpawnParameters);
	if (!Ghost)
	{
		Error = LOCTEXT("SpawnFailed", "Could not create a ghost actor.");
		return nullptr;
	}
	Ghost->SetActorLabel(TEXT("Ghost"));
	Ghost->bIsEditorOnlyActor = true;
	Ghost->Tags.Add(FrameTag);

	UMaterial* Material = NewObject<UMaterial>(Ghost, NAME_None, RF_Transactional);
	Material->BlendMode = BLEND_TranslucentGreyTransmittance;
	Material->SetShadingModel(MSM_DefaultLit);
	Material->TwoSided = false;
	UMaterialExpressionConstant3Vector* Color = NewObject<UMaterialExpressionConstant3Vector>(Material);
	Color->Constant = FProcAnimModule::PASettings->GhostCaptureColor;
	Material->GetExpressionCollection().AddExpression(Color);
	Material->GetEditorOnlyData()->BaseColor.Connect(0, Color);
	UMaterialExpressionConstant* Opacity = NewObject<UMaterialExpressionConstant>(Material);
	Opacity->R = FProcAnimModule::PASettings->GhostCaptureOpacity;
	Material->GetExpressionCollection().AddExpression(Opacity);
	Material->GetEditorOnlyData()->Opacity.Connect(0, Opacity);
	Material->PostEditChange();

	UStaticMesh* Mesh = NewObject<UStaticMesh>(Ghost, NAME_None, RF_Transactional);
	Mesh->bAllowCPUAccess = true;
	const TPolygonGroupAttributesRef<FName> SlotNames = Attributes.GetPolygonGroupMaterialSlotNames();
	for (const FPolygonGroupID Group : Description.PolygonGroups().GetElementIDs())
	{
		Mesh->GetStaticMaterials().Add(FStaticMaterial(Material, SlotNames[Group], SlotNames[Group]));
	}
	UStaticMesh::FBuildMeshDescriptionsParams BuildParams;
	BuildParams.bFastBuild = true;
	BuildParams.bAllowCpuAccess = true;
	if (!Mesh->BuildFromMeshDescriptions({&Description}, BuildParams))
	{
		Ghost->Destroy();
		Error = LOCTEXT("BuildFailed", "Could not build the ghost mesh.");
		return nullptr;
	}
	UStaticMeshComponent* Component = Ghost->GetStaticMeshComponent();
	Component->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Component->SetStaticMesh(Mesh);
	Component->SetCastShadow(false);
	Ghost->MarkPackageDirty();
	Error = FText::GetEmpty();
	return Ghost;
}

#undef LOCTEXT_NAMESPACE
