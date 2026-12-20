#pragma once

#include "EditorWorldExtension.h"
#include "MotionTrailBrush.h"
#include "MotionTrailViewportExtension.generated.h"

namespace MotionTrailSmoothing { class FSession; }

UCLASS()
class UMotionTrailViewportExtension : public UEditorWorldExtension
{
	GENERATED_BODY()

public:
	void SetSession(const TSharedPtr<MotionTrailSmoothing::FSession>& InSession);
	virtual void Init() override;
	virtual void Shutdown() override;
	virtual void Tick(float DeltaSeconds) override;
	virtual bool InputKey(FEditorViewportClient* Client, FViewport* Viewport, FKey Key, EInputEvent Event) override;
	virtual bool InputAxis(FEditorViewportClient* Client, FViewport* Viewport, int32 ControllerId,
		FKey Key, float Delta, float DeltaTime) override;

private:
	bool GetRay(FEditorViewportClient* Client, FViewport* Viewport, FVector& Origin, FVector& Direction) const;
	bool GetDragPosition(FEditorViewportClient* Client, FViewport* Viewport, FVector& Position) const;
	void Paint(const FVector& Position, bool bSmooth);
	void Draw(UCanvas* Canvas, APlayerController* PlayerController) const;

	TWeakPtr<MotionTrailSmoothing::FSession> Session;
	TArray<MotionTrailSmoothing::FPoint> BeforeStroke;
	TArray<MotionTrailSmoothing::FPoint> BeforeOriginalPoints;
	FVector BeforeOffset = FVector::ZeroVector;
	FVector PlanePoint = FVector::ZeroVector;
	FVector PlaneNormal = FVector::UpVector;
	FVector LastPosition = FVector::ZeroVector;
	FViewport* DragViewport = nullptr;
	bool bDragging = false;
	bool bDraggingOffset = false;
	int32 OffsetSampleIndex = INDEX_NONE;
	FDelegateHandle DrawHandle;
};
