#include "MotionTrailViewportExtension.h"

#include "Debug/DebugDrawService.h"
#include "Editor.h"
#include "EditorViewportClient.h"
#include "Engine/Canvas.h"
#include "Engine/World.h"
#include "InputCoreTypes.h"
#include "MotionTrailSession.h"
#include "CanvasItem.h"
#include "SceneView.h"
#include "UnrealClient.h"
#include "ProfilingDebugging/CpuProfilerTrace.h"

void UMotionTrailViewportExtension::Init()
{
	DrawHandle = UDebugDrawService::Register(TEXT("Editor"),
		FDebugDrawDelegate::CreateUObject(this, &UMotionTrailViewportExtension::Draw));
}

void UMotionTrailViewportExtension::Shutdown()
{
	SetSession(nullptr);
	UDebugDrawService::Unregister(DrawHandle);
	DrawHandle.Reset();
}

void UMotionTrailViewportExtension::SetSession(const TSharedPtr<MotionTrailSmoothing::FSession>& InSession)
{
	Session = InSession;
	SetActive(InSession.IsValid());
	bDragging = false;
	DragViewport = nullptr;
}

void UMotionTrailViewportExtension::Tick(float DeltaSeconds)
{
	const TSharedPtr<MotionTrailSmoothing::FSession> State = Session.Pin();
	if (State && State->HasPreview() && GEditor)
	{
		GEditor->RedrawLevelEditingViewports();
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
		const double Speed = MaxSpacing > UE_SMALL_NUMBER ? Distance - MinSpacing / MaxSpacing - MinSpacing: 0.0;
		const FLinearColor Slow(0.0f, 0.3f, 1.0f);
		const FLinearColor Medium(1.0f, 1.0f, 0.0f);
		const FLinearColor Fast(1.0f, 0.0f, 0.0f);
		return Distance <= AverageSpacing ? FMath::Lerp(Slow, Medium, static_cast<float>(Distance/AverageSpacing) ): FMath::Lerp(Medium, Fast, static_cast<float>((Distance-AverageSpacing)/(MaxSpacing - AverageSpacing)));
	};
	for (int32 Index = 1; Index < State->Points.Num(); ++Index)
	{
		DrawLine(State->OriginalPoints[Index - 1].Position, State->OriginalPoints[Index].Position, FLinearColor::Gray, State->TrailThickness * 0.5);
		DrawLine(State->Points[Index - 1].Position, State->Points[Index].Position,
			TrailColor(State->Points[Index - 1].Position, State->Points[Index].Position), State->TrailThickness);
	}
	if (State->bLoop && State->Points.Num() > 2)
	{
		DrawLine(State->Points.Last().Position, State->Points[0].Position,
			TrailColor(State->Points.Last().Position, State->Points[0].Position), 2.0f);
	}
	if (State->bShowFrameMarkers)
	{
		for (int32 Index = 0; Index < State->Points.Num(); ++Index)
		{
			FVector2D Pixel;
			if (Canvas->SceneView->WorldToPixel(State->Points[Index].Position, Pixel))
			{
				FVector2D PreviousPixel;
				FVector2d NextPixel;
				if (Index > 0 && Canvas->SceneView->WorldToPixel(State->Points[Index - 1].Position, PreviousPixel) 
					&& Index < State->Points.Num() - 1 && Canvas->SceneView->WorldToPixel(State->Points[Index + 1].Position, NextPixel))
				{
					FVector2D Normal = (NextPixel - PreviousPixel).GetSafeNormal();
					FVector2D Tangent(-Normal.Y, Normal.X);
					FCanvasLineItem Marker(Pixel - Tangent * 10.0f, Pixel + Tangent * 10.0f);
					Marker.SetColor(FLinearColor::White);
					Canvas->Canvas->DrawItem(Marker);
				}
			}
		}
	}
	if (bDragging)
	{
		const FVector Right = Canvas->SceneView->GetViewRight();
		const FVector Up = Canvas->SceneView->GetViewUp();
		for (int32 Index = 0; Index < 32; ++Index)
		{
			const double A = 2.0 * PI * Index / 32.0;
			const double B = 2.0 * PI * (Index + 1) / 32.0;
			DrawLine(LastPosition + State->Radius * (Right * FMath::Cos(A) + Up * FMath::Sin(A)),
				LastPosition + State->Radius * (Right * FMath::Cos(B) + Up * FMath::Sin(B)), FLinearColor::Yellow, 1.0f);
		}
	}
}

bool UMotionTrailViewportExtension::GetRay(FEditorViewportClient* Client, FViewport* Viewport,
	FVector& Origin, FVector& Direction) const
{
	if (!Client || !Viewport || !Client->GetScene())
	{
		return false;
	}
	FSceneViewFamilyContext ViewFamily(FSceneViewFamily::ConstructionValues(Viewport, Client->GetScene(), Client->EngineShowFlags)
		.SetRealtimeUpdate(Client->IsRealtime()));
	const FSceneView* View = Client->CalcSceneView(&ViewFamily);
	if (!View)
	{
		return false;
	}
	FIntPoint MousePosition(Viewport->GetMouseX(), Viewport->GetMouseY());
	if (bDragging)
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

void UMotionTrailViewportExtension::Paint(const FVector& Position, bool bSmooth)
{
	TRACE_CPUPROFILER_EVENT_SCOPE(MotionTrail_Paint);
	using namespace MotionTrailSmoothing;
	const TSharedPtr<FSession> State = Session.Pin();
	if (!State || !State->HasValidSource())
	{
		return;
	}
	const FBrush Brush{Position, FMath::Min(State->InnerRadius, State->Radius), State->Radius};
	if (bDraggingOffset)
	{
		State->MoveOffset(Position - LastPosition, OffsetSampleIndex);
	}
	else if (bSmooth)
	{
		Smooth(State->Points, Brush, State->Strength, State->bLoop);
	}
	else
	{
		Smudge(State->Points, Brush, Position - LastPosition);
	}
	State->ConstrainPreview();
	LastPosition = Position;
}

bool UMotionTrailViewportExtension::InputKey(FEditorViewportClient* Client, FViewport* Viewport, FKey Key, EInputEvent Event)
{
	const TSharedPtr<MotionTrailSmoothing::FSession> State = Session.Pin();
	if (!State || !State->HasValidSource())
	{
		bDragging = false;
		DragViewport = nullptr;
		return false;
	}
	if (bDragging && Key == EKeys::Escape && Event == IE_Pressed)
	{
		State->Points = BeforeStroke;
		State->OriginalPoints = BeforeOriginalPoints;
		State->LocalOffset = State->CapturedOffset = BeforeOffset;
		State->SyncNativeTrail();
		bDragging = false;
		DragViewport = nullptr;
		return true;
	}
	if (Key != EKeys::LeftMouseButton && Key != EKeys::MiddleMouseButton)
	{
		return false;
	}
	const FKey DragKey = bDraggingOffset ? EKeys::MiddleMouseButton : EKeys::LeftMouseButton;
	if (bDragging && Key == DragKey && Viewport == DragViewport && Event == IE_Released)
	{
		bDragging = false;
		DragViewport = nullptr;
		if (!bDraggingOffset && State->HasChanges())
		{
			State->StrokeStatus = TEXT("Preview staged; animation is unchanged until Apply preview.");
		}
		return true;
	}
	const bool bCtrl = Viewport->KeyState(EKeys::LeftControl) || Viewport->KeyState(EKeys::RightControl);
	const bool bOffsetGesture = Key == EKeys::MiddleMouseButton && bCtrl;
	if (bDragging || Event != IE_Pressed || Viewport->KeyState(EKeys::LeftAlt) || Viewport->KeyState(EKeys::RightAlt)
		|| (!bOffsetGesture && (Key != EKeys::LeftMouseButton || bCtrl)))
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
	BeforeStroke = State->Points;
	BeforeOriginalPoints = State->OriginalPoints;
	BeforeOffset = State->CapturedOffset;
	bDragging = true;
	bDraggingOffset = bOffsetGesture;
	OffsetSampleIndex = ClosestIndex;
	DragViewport = Viewport;
	if (!bOffsetGesture && (Viewport->KeyState(EKeys::LeftShift) || Viewport->KeyState(EKeys::RightShift)))
	{
		Paint(LastPosition, true);
	}
	return true;
}

bool UMotionTrailViewportExtension::InputAxis(FEditorViewportClient* Client, FViewport* Viewport,
	int32 ControllerId, FKey Key, float Delta, float DeltaTime)
{
	if (!bDragging || Viewport != DragViewport || (Key != EKeys::MouseX && Key != EKeys::MouseY))
	{
		return false;
	}
	FVector Position;
	if (GetDragPosition(Client, Viewport, Position))
	{
		Paint(Position, Viewport->KeyState(EKeys::LeftShift) || Viewport->KeyState(EKeys::RightShift));
	}
	return true;
}
