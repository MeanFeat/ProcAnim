#include "MotionTrailViewportExtension.h"

#include "Debug/DebugDrawService.h"
#include "Editor.h"
#include "EditorViewportClient.h"
#include "Engine/Canvas.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "InputCoreTypes.h"
#include "ISequencer.h"
#include "LevelEditor.h"
#include "MotionTrailSession.h"
#include "CanvasItem.h"
#include "Modules/ModuleManager.h"
#include "SceneView.h"
#include "SLevelViewport.h"
#include "UnrealClient.h"
#include "ProfilingDebugging/CpuProfilerTrace.h"
#include "Slate/SceneViewport.h"

#define LOCTEXT_NAMESPACE "MotionTrailViewport"

void UMotionTrailViewportExtension::Init()
{
	DrawHandle = UDebugDrawService::Register(TEXT("Editor"), FDebugDrawDelegate::CreateUObject(this, &UMotionTrailViewportExtension::Draw));
}

void UMotionTrailViewportExtension::Shutdown()
{
	SetSession(nullptr);
	UDebugDrawService::Unregister(DrawHandle);
	DrawHandle.Reset();
}

void UMotionTrailViewportExtension::SetSession(const TSharedPtr<MotionTrailSmoothing::FSession>& InSession)
{
	CancelGesture();
	Session = InSession;
	SetActive(InSession.IsValid());
}

void UMotionTrailViewportExtension::SetOnExitBrushMode(FSimpleDelegate InCallback)
{
	OnExitBrushMode = MoveTemp(InCallback);
}

void UMotionTrailViewportExtension::CancelGesture()
{
	if (const TSharedPtr<MotionTrailSmoothing::FSession> State = Session.Pin(); State && State->HasActiveStroke())
	{
		State->CancelStroke();
	}
	ActiveOperation = EPaintOperation::None;
	bHasBrushPosition = false;
	DragViewport = nullptr;
	OffsetSampleIndex = INDEX_NONE;
}

void UMotionTrailViewportExtension::RequestExitBrushMode()
{
	CancelGesture();
	OnExitBrushMode.ExecuteIfBound();
}

void UMotionTrailViewportExtension::Tick(float DeltaSeconds)
{
	const TSharedPtr<MotionTrailSmoothing::FSession> State = Session.Pin();
	if (State && !State->HasValidSource())
	{
		RequestExitBrushMode();
		return;
	}
	if (!State || !GEditor)
	{
		return;
	}
	GEditor->RedrawLevelEditingViewports();
	if (!IsDragging())
	{
		const FLevelEditorModule* LevelEditorModule = FModuleManager::GetModulePtr<FLevelEditorModule>(TEXT("LevelEditor"));
		const TSharedPtr<ILevelEditor> LevelEditor = LevelEditorModule ? LevelEditorModule->GetFirstLevelEditor() : nullptr;
		if (!LevelEditor)
		{
			return;
		}
		for (const TSharedPtr<SLevelViewport>& LevelViewport : LevelEditor->GetViewports())
		{
			if (!LevelViewport || !LevelViewport->IsVisible() || !LevelViewport->IsHovered())
			{
				continue;
			}
			const TSharedPtr<FSceneViewport> Viewport = LevelViewport->GetSceneViewport();
			const TSharedPtr<FEditorViewportClient> Client = LevelViewport->GetViewportClient();
			if (!Viewport || !Client || !Client->GetScene() || Client->GetScene()->GetWorld() != GetWorld())
			{
				continue;
			}
			const FIntPoint MousePosition(Viewport->GetMouseX(), Viewport->GetMouseY());
			const FIntPoint ViewportSize = Viewport->GetSizeXY();
			if (MousePosition.X < 0 || MousePosition.Y < 0
				|| MousePosition.X >= ViewportSize.X || MousePosition.Y >= ViewportSize.Y)
			{
				break;
			}
			FVector HoverPosition;
			if (GetBrushPosition(Client.Get(), Viewport.Get(), HoverPosition))
			{
				BrushPosition = HoverPosition;
				bHasBrushPosition = true;
			}
			break;
		}
	}
}

void UMotionTrailViewportExtension::Draw(UCanvas* Canvas, APlayerController* PlayerController) const
{
	const TSharedPtr<MotionTrailSmoothing::FSession> State = Session.Pin();
	if (!State || !State->HasPreview() || !Canvas || !Canvas->Canvas || !Canvas->SceneView
		|| !Canvas->SceneView->Family || !Canvas->SceneView->Family->Scene
		|| Canvas->SceneView->Family->Scene->GetWorld() != GetWorld())
	{
		return;
	}
	const auto DrawLine = [Canvas](const FVector& A, const FVector& B, const FLinearColor& Color, float Thickness)
	{
		FVector2D Start, End;
		if (Canvas->SceneView->WorldToPixel(A, Start) && Canvas->SceneView->WorldToPixel(B, End))
		{
			FCanvasLineItem Line(Start, End);
			Line.SetColor(Color);
			Line.LineThickness = Thickness;
			Canvas->Canvas->DrawItem(Line);
		}
	};
	double AverageSpacing = 0.0;
	double MinSpacing = 99999.0;
	double MaxSpacing = 0.0;
	if (State->bShowSpeedHeatmap)
	{
		for (int32 Index = 1; Index < State->Points.Num(); ++Index)
		{
			const double PointDistance = FVector::Distance(State->Points[Index - 1].Position, State->Points[Index].Position);
			AverageSpacing += PointDistance;
			MaxSpacing = FMath::Max(MaxSpacing, PointDistance);
			MinSpacing = FMath::Min(MinSpacing, PointDistance);
		}
		if (State->bLoop && State->Points.Num() > 2)
		{
			const double PointDistance = FVector::Distance(State->Points.Last().Position, State->Points[0].Position);
			AverageSpacing += PointDistance;
			MaxSpacing = FMath::Max(MaxSpacing, PointDistance);
			MinSpacing = FMath::Min(MinSpacing, PointDistance);
		}
		AverageSpacing /= FMath::Max(1, State->Points.Num() - 1);
	}
	const auto TrailColor = [&State, MinSpacing, MaxSpacing, AverageSpacing](const FVector& A, const FVector& B)
	{
		if (!State->bShowSpeedHeatmap || MinSpacing >= MaxSpacing || AverageSpacing <= UE_SMALL_NUMBER || State->Points.Num() < 2)
		{
			return FLinearColor(0, 1, 1);
		}
		
		const double Distance = FVector::Distance(A, B);
		constexpr FLinearColor Slow(0.0f, 0.3f, 1.0f);
		constexpr FLinearColor Medium(1.0f, 1.0f, 0.0f);
		constexpr FLinearColor Fast(1.0f, 0.0f, 0.0f);
		if (Distance <= AverageSpacing)
		{
			return FMath::Lerp(Slow, Medium, static_cast<float>((Distance-MinSpacing)/(AverageSpacing-MinSpacing)) );
		}
		else
		{
			return FMath::Lerp(Medium, Fast, static_cast<float>((Distance-AverageSpacing)/(MaxSpacing - AverageSpacing)));
		}
	};
	for (int32 Index = 1; Index < State->Points.Num(); ++Index)
	{
		DrawLine(State->OriginalPoints[Index - 1].Position, State->OriginalPoints[Index].Position, FLinearColor::Gray, State->TrailThickness * 0.5);
		DrawLine(State->Points[Index - 1].Position, State->Points[Index].Position, TrailColor(State->Points[Index - 1].Position, State->Points[Index].Position), State->TrailThickness);
	}
	if (State->bLoop && State->Points.Num() > 2)
	{
		DrawLine(State->Points.Last().Position, State->Points[0].Position,
			TrailColor(State->Points.Last().Position, State->Points[0].Position), 2.0f);
	}
	if (State->bShowFrameMarkers)
	{
		int32 CurrentFrame = INDEX_NONE;
		if (const TSharedPtr<ISequencer> Sequencer = State->Sequencer.Pin())
		{
			const FQualifiedFrameTime LocalTime = Sequencer->GetLocalTime();
			CurrentFrame = FFrameRate::TransformTime(LocalTime.Time, LocalTime.Rate,
				State->CapturedDisplayRate).RoundToFrame().Value;
		}
		for (int32 Index = 0; Index < State->Points.Num(); ++Index)
		{
			FVector2D Pixel;
			if (Canvas->SceneView->WorldToPixel(State->Points[Index].Position, Pixel))
			{
				const int32 PreviousIndex = Index > 0 ? Index - 1 : (State->bLoop ? State->Points.Num() - 1 : Index);
				const int32 NextIndex = Index < State->Points.Num() - 1 ? Index + 1 : (State->bLoop ? 0 : Index);
				FVector2D PreviousPixel;
				FVector2D NextPixel;
				if (PreviousIndex != NextIndex
					&& Canvas->SceneView->WorldToPixel(State->Points[PreviousIndex].Position, PreviousPixel)
					&& Canvas->SceneView->WorldToPixel(State->Points[NextIndex].Position, NextPixel))
				{
					const FVector2D Normal = (NextPixel - PreviousPixel).GetSafeNormal();
					const FVector2D Tangent(-Normal.Y, Normal.X);
					const bool bCurrentFrame = State->Frames.IsValidIndex(Index) && State->Frames[Index].Value == CurrentFrame;
					const float MarkerHeight = static_cast<float>(State->TrailThickness * 1.25) * (bCurrentFrame ? 1.5f : 1.0f);
					FCanvasLineItem Marker(Pixel - Tangent * MarkerHeight * 0.5f, Pixel + Tangent * MarkerHeight * 0.5f);
					Marker.SetColor(bCurrentFrame ? FLinearColor::Green : FLinearColor::White);
					Marker.LineThickness = bCurrentFrame ? 2.f : 1.f;
					Canvas->Canvas->DrawItem(Marker);
				}
			}
		}
	}
	if (bHasBrushPosition)
	{
		const FVector Right = Canvas->SceneView->GetViewRight();
		const FVector Up = Canvas->SceneView->GetViewUp();
		const double InnerRadius = FMath::Min(State->InnerRadius, State->Radius);
		for (int32 Index = 0; Index < 32; ++Index)
		{
			const double A = 2.0 * PI * Index / 32.0;
			const double B = 2.0 * PI * (Index + 1) / 32.0;
			const FVector DirectionA = Right * FMath::Cos(A) + Up * FMath::Sin(A);
			const FVector DirectionB = Right * FMath::Cos(B) + Up * FMath::Sin(B);
			DrawLine(BrushPosition + State->Radius * DirectionA,
				BrushPosition + State->Radius * DirectionB, FLinearColor::White, 1.0f);
			if (InnerRadius > UE_SMALL_NUMBER)
			{
				FLinearColor InnerColor = FLinearColor::Gray;
				InnerColor.A = 0.5f;
				DrawLine(BrushPosition + InnerRadius * DirectionA,
					BrushPosition + InnerRadius * DirectionB, InnerColor, 1.0f);
			}
		}
	}
	if (GEngine && GEngine->GetMediumFont())
	{
		FText Operation;
		switch (ActiveOperation)
		{
		case EPaintOperation::Smooth:
			Operation = LOCTEXT("Smooth", "Smooth");
			break;
		case EPaintOperation::Erase:
			Operation = LOCTEXT("Erase", "Erase");
			break;
		case EPaintOperation::MoveOffset:
			Operation = FText::Format(LOCTEXT("MovingOffset", "Moving offset (local): X={0} Y={1} Z={2}"),
				FText::AsNumber(State->LocalOffset.X), FText::AsNumber(State->LocalOffset.Y),
				FText::AsNumber(State->LocalOffset.Z));
			break;
		case EPaintOperation::ResizeRadius:
			Operation = FText::Format(LOCTEXT("ResizingRadius", "Resizing radius: {0}"),
				FText::AsNumber(State->Radius));
			break;
		case EPaintOperation::ResizeInnerRadius:
			Operation = FText::Format(LOCTEXT("ResizingInnerRadius", "Resizing inner radius: {0}"),
				FText::AsNumber(State->InnerRadius));
			break;
		case EPaintOperation::None:
		case EPaintOperation::Smudge:
		default:
			Operation = LOCTEXT("Smudge", "Smudge");
			break;
		}
		const FText Status = FText::Format(LOCTEXT("ControlOperation", "{0}: {1}"),
			FText::FromName(State->ControlName), Operation);
		float TextWidth = 0.0f;
		float TextHeight = 0.0f;
		Canvas->StrLen(GEngine->GetSmallFont(), Status.ToString(), TextWidth, TextHeight);
		const float X = (Canvas->ClipX * 0.5f)  - (TextWidth * 0.5f);
		const float Y = FMath::Max(4.0f, Canvas->ClipY - TextHeight - 24.0f);
		FCanvasTileItem Background(FVector2D(X - 4.0f, Y - 3.0f), FVector2D(TextWidth + 8.0f, TextHeight + 6.0f), FLinearColor(0.0f, 0.0f, 0.0f, 0.65f));
		Background.BlendMode = SE_BLEND_Translucent;
		Canvas->Canvas->DrawItem(Background);
		FCanvasTextItem TextItem(FVector2D(X, Y), Status, GEngine->GetMediumFont(), FLinearColor::Yellow);
		TextItem.EnableShadow(FLinearColor::Black);
		Canvas->Canvas->DrawItem(TextItem);
	}
}

bool UMotionTrailViewportExtension::GetRay(FEditorViewportClient* Client, FViewport* Viewport, FVector& Origin, FVector& Direction) const
{
	if (!Client || !Viewport || !Client->GetScene())
	{
		return false;
	}
	FSceneViewFamilyContext ViewFamily(FSceneViewFamily::ConstructionValues(Viewport, Client->GetScene(), Client->EngineShowFlags).SetRealtimeUpdate(Client->IsRealtime()));
	const FSceneView* View = Client->CalcSceneView(&ViewFamily);
	if (!View)
	{
		return false;
	}
	FIntPoint MousePosition(Viewport->GetMouseX(), Viewport->GetMouseY());
	if (IsDragging())
	{
		Viewport->GetUnboundedMousePos(MousePosition);
	}
	View->DeprojectFVector2D(FVector2D(MousePosition), Origin, Direction);
	return !Direction.IsNearlyZero();
}

bool UMotionTrailViewportExtension::GetDragPosition(FEditorViewportClient* Client, FViewport* Viewport, FVector& Position) const
{
	FVector Origin, Direction;
	if (!GetRay(Client, Viewport, Origin, Direction))
	{
		return false;
	}
	const double Denominator = FVector::DotProduct(Direction, PlaneNormal);
	if (FMath::IsNearlyZero(Denominator))
	{
		return false;
	}
	const double T = FVector::DotProduct(PlanePoint - Origin, PlaneNormal) / Denominator;
	if (T < 0.0)
	{
		return false;
	}
	Position = Origin + Direction * T;
	return true;
}

bool UMotionTrailViewportExtension::GetBrushPosition(FEditorViewportClient* Client, FViewport* Viewport, FVector& Position)
{
	const TSharedPtr<MotionTrailSmoothing::FSession> State = Session.Pin();
	FVector Origin, Direction;
	if (!State || State->Points.IsEmpty() || !GetRay(Client, Viewport, Origin, Direction))
	{
		return false;
	}
	double ClosestDistance = TNumericLimits<double>::Max();
	int32 ClosestIndex = INDEX_NONE;
	for (int32 Index = 0; Index < State->Points.Num(); ++Index)
	{
		const FVector& Point = State->Points[Index].Position;
		const double DistanceAlongRay = FVector::DotProduct(Point - Origin, Direction);
		if (DistanceAlongRay < 0.0)
		{
			continue;
		}
		const double Distance = FVector::Distance(Point, Origin + Direction * DistanceAlongRay);
		if (Distance < ClosestDistance)
		{
			ClosestDistance = Distance;
			ClosestIndex = Index;
		}
	}
	if (ClosestIndex == INDEX_NONE)
	{
		return false;
	}
	PlanePoint = State->Points[ClosestIndex].Position;
	PlaneNormal = Client->GetViewRotation().Vector();
	return GetDragPosition(Client, Viewport, Position);
}

void UMotionTrailViewportExtension::Paint(const FVector& Position, const EPaintOperation Operation)
{
	TRACE_CPUPROFILER_EVENT_SCOPE(MotionTrail_Paint);
	using namespace MotionTrailSmoothing;
	const TSharedPtr<FSession> State = Session.Pin();
	if (!State || !State->HasValidSource())
	{
		return;
	}
	
	const FBrush Brush{Position, FMath::Min(State->InnerRadius, State->Radius), State->Radius, State->Falloff};
	switch (Operation)
	{
	case EPaintOperation::Smooth:
		{
			Smooth(State->Points, Brush, State->Strength, State->bLoop);
		} break;
	case EPaintOperation::Erase:
		{
			Erase(State->Points, State->OriginalPoints, Brush, State->Strength);
		} break;
	case EPaintOperation::MoveOffset:
		{
			State->MoveOffset(Position - LastPosition, OffsetSampleIndex);
		} break;
	case EPaintOperation::ResizeRadius:
		{
			State->Radius += (Position - LastPosition).X;
			State->Radius = FMath::Max(State->Radius, 0.1);
			if (State->InnerRadius > State->Radius)
			{
				State->InnerRadius = State->Radius;
			}
		} break;
	case EPaintOperation::ResizeInnerRadius:
	{
		State->InnerRadius += (Position - LastPosition).X;
		State->InnerRadius = FMath::Clamp(State->InnerRadius, 0.0, State->Radius);
	} break;
	case EPaintOperation::Smudge: // fall through
	default:
		{
			Smudge(State->Points, Brush, Position - LastPosition);
		}
	}
	
	State->ConstrainPreview();
	LastPosition = Position;
}

bool UMotionTrailViewportExtension::InputKey(FEditorViewportClient* Client, FViewport* Viewport, FKey Key, EInputEvent Event)
{
	const TSharedPtr<MotionTrailSmoothing::FSession> State = Session.Pin();
	if (State && Key == EKeys::Escape && Event == IE_Pressed)
	{
		RequestExitBrushMode();
		return true;
	}
	if (!State)
	{
		return false;
	}
	if (!State->HasValidSource())
	{
		RequestExitBrushMode();
		return false;
	}
	if (!Viewport)
	{
		return false;
	}
	const bool bCtrl = Viewport->KeyState(EKeys::LeftControl) || Viewport->KeyState(EKeys::RightControl);
	if (Key == EKeys::Z && bCtrl && Event == IE_Pressed && State->UndoStroke())
	{
		State->StrokeStatus = TEXT("The last brush gesture was undone.");
		return true;
	}
	if (Key != EKeys::LeftMouseButton && Key != EKeys::MiddleMouseButton)
	{
		return false;
	}
	const FKey DragKey = ActiveOperation == EPaintOperation::MoveOffset ? EKeys::MiddleMouseButton : EKeys::LeftMouseButton;
	if (IsDragging() && Key == DragKey && Event == IE_Released)
	{
		State->bIsTrailDirty = State->CommitStroke();
		ActiveOperation = EPaintOperation::None;
		DragViewport = nullptr;
		OffsetSampleIndex = INDEX_NONE;
		return true;
	}
	const bool bOffsetGesture = Key == EKeys::MiddleMouseButton && bCtrl;
	if (IsDragging() || Event != IE_Pressed || Viewport->KeyState(EKeys::LeftAlt) || Viewport->KeyState(EKeys::RightAlt) || (!bOffsetGesture && (Key != EKeys::LeftMouseButton || bCtrl)))
	{
		return false;
	}
	FVector Origin, Direction;
	if (!GetRay(Client, Viewport, Origin, Direction))
	{
		return false;
	}
	double BestDistance = State->Radius;
	int32 ClosestIndex = INDEX_NONE;
	for (int32 Index = 0; Index < State->Points.Num(); ++Index)
	{
		const MotionTrailSmoothing::FPoint& Point = State->Points[Index];
		const double T = FVector::DotProduct(Point.Position - Origin, Direction);
		if (T < 0.0)
		{
			continue;
		}
		const double Distance = FVector::Distance(Point.Position, Origin + Direction * T);
		if (Distance <= BestDistance)
		{
			BestDistance = Distance;
			ClosestIndex = Index;
		}
	}
	if (ClosestIndex == INDEX_NONE)
	{
		return false;
	}
	PlanePoint = State->Points[ClosestIndex].Position;
	PlaneNormal = Client->GetViewRotation().Vector();
	if (!GetDragPosition(Client, Viewport, LastPosition))
	{
		return false;
	}
	if (!State->BeginStroke())
	{
		return false;
	}
	if (bOffsetGesture)
	{
		ActiveOperation = EPaintOperation::MoveOffset;
	}
	else if (Viewport->KeyState(EKeys::LeftShift) || Viewport->KeyState(EKeys::RightShift))
	{
		ActiveOperation = EPaintOperation::Smooth;
	}
	else if (Viewport->KeyState(EKeys::X))
	{
		ActiveOperation = EPaintOperation::Erase;
	}
	else if (Viewport->KeyState(EKeys::R))
	{
		ActiveOperation = EPaintOperation::ResizeRadius;
	}
	else if (Viewport->KeyState(EKeys::T))
	{
		ActiveOperation = EPaintOperation::ResizeInnerRadius;
	}
	else
	{
		ActiveOperation = EPaintOperation::Smudge;
	}
	OffsetSampleIndex = ClosestIndex;
	DragViewport = Viewport;
	BrushPosition = LastPosition;
	bHasBrushPosition = true;
	return true;
}

bool UMotionTrailViewportExtension::InputAxis(FEditorViewportClient* Client, FViewport* Viewport,
	int32 ControllerId, FKey Key, float Delta, float DeltaTime)
{
	const TSharedPtr<MotionTrailSmoothing::FSession> State = Session.Pin();
	if (!State || !State->HasValidSource())
	{
		RequestExitBrushMode();
		return false;
	}
	if (Key != EKeys::MouseX && Key != EKeys::MouseY)
	{
		return false;
	}
	if (!IsDragging())
	{
		FVector Position;
		if (GetBrushPosition(Client, Viewport, Position))
		{
			BrushPosition = Position;
			bHasBrushPosition = true;
		}
		return false;
	}
	if (Viewport != DragViewport)
	{
		return false;
	}
	FVector Position;
	if (GetDragPosition(Client, Viewport, Position))
	{
		Paint(Position, ActiveOperation);
		if (ActiveOperation != EPaintOperation::ResizeRadius && ActiveOperation != EPaintOperation::ResizeInnerRadius)
		{
			BrushPosition = Position;
		}
		bHasBrushPosition = true;
	}
	return true;
}

#undef LOCTEXT_NAMESPACE
