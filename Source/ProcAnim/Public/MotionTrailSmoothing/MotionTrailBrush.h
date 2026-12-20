#pragma once

#include "CoreMinimal.h"

namespace MotionTrailSmoothing
{
	struct FPoint
	{
		FVector Position = FVector::ZeroVector;
		bool bLocked = false;
	};

	struct FBrush
	{
		FVector Center = FVector::ZeroVector;
		double InnerRadius = 0.0;
		double Radius = 1.0;
	};

	// All points are sampled from control transforms using the same local-space offset.
	TArray<FPoint> MakeOffsetTrail(const TArray<FTransform>& ControlTransforms, const FVector& LocalOffset);

	// Return false without changing Points if brush settings or inputs are invalid.
	bool Smudge(TArray<FPoint>& Points, const FBrush& Brush, const FVector& Delta);
	bool Smooth(TArray<FPoint>& Points, const FBrush& Brush, double Strength, bool bLoop);
}
