#pragma once

#include "EditorWorldExtension.h"
#include "MotionTrailBrush.h"
#include "MotionTrailViewportExtension.generated.h"

namespace MotionTrailSmoothing { class FSession; }

enum class EPaintOperation : uint8
{
	Smudge,
	Smooth,
	Erase,
	MoveOffset,
	ResizeRadius,
	ResizeInnerRadius
};

UCLASS()
class UMotionTrailViewportExtension : public UEditorWorldExtension
{
	GENERATED_BODY()

public:
	void SetSession(const TSharedPtr<MotionTrailSmoothing::FSession>& InSession);
	void SetOnExitBrushMode(FSimpleDelegate InCallback);
	void CancelGesture();
	virtual void Init() override;
	virtual void Shutdown() override;
	virtual void Tick(float DeltaSeconds) override;
	virtual bool InputKey(FEditorViewportClient* Client, FViewport* Viewport, FKey Key, EInputEvent Event) override;
	virtual bool InputAxis(FEditorViewportClient* Client, FViewport* Viewport, int32 ControllerId,
		FKey Key, float Delta, float DeltaTime) override;

private:
	bool GetRay(FEditorViewportClient* Client, FViewport* Viewport, FVector& Origin, FVector& Direction) const;
	bool GetDragPosition(FEditorViewportClient* Client, FViewport* Viewport, FVector& Position) const;
	bool GetBrushPosition(FEditorViewportClient* Client, FViewport* Viewport, FVector& Position);
	void RequestExitBrushMode();
	void Paint(const FVector& Position, EPaintOperation Operation);
	void Draw(UCanvas* Canvas, APlayerController* PlayerController) const;

	TWeakPtr<MotionTrailSmoothing::FSession> Session;
	FSimpleDelegate OnExitBrushMode;
	FVector PlanePoint = FVector::ZeroVector;
	FVector PlaneNormal = FVector::UpVector;
	FVector LastPosition = FVector::ZeroVector;
	FVector BrushPosition = FVector::ZeroVector;
	FViewport* DragViewport = nullptr;
	FViewport* CursorViewport = nullptr;
	FViewport* ResizeViewport = nullptr;
	bool bDragging = false;
	bool bDraggingOffset = false;
	bool bResizingRadius = false;
	bool bHasBrushPosition = false;
	int32 OffsetSampleIndex = INDEX_NONE;
	double ResizeStartRadius = 0.0;
	FDelegateHandle DrawHandle;
};
