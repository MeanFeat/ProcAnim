#include "MotionTrailSolve.h"

namespace MotionTrailSmoothing
{
	bool SolvePoint(const FTransform& Original, const FVector& LocalOffset,
		const FVector& Target, ESolveMode Mode, FTransform& OutTransform)
	{
		if (!Original.IsValid() || LocalOffset.ContainsNaN() || Target.ContainsNaN())
		{
			return false;
		}

		const FVector OriginalPoint = Original.TransformPosition(LocalOffset);
		FTransform Result = Original;
		switch (Mode)
		{
		case ESolveMode::Translation:
			Result.AddToTranslation(Target - OriginalPoint);
			break;
		case ESolveMode::Rotation:
		{
			const FVector From = OriginalPoint - Original.GetTranslation();
			const FVector To = Target - Original.GetTranslation();
			if (From.IsNearlyZero() || To.IsNearlyZero())
			{
				return false;
			}
			const FQuat Delta = FQuat::FindBetweenNormals(From.GetSafeNormal(), To.GetSafeNormal());
			Result.SetRotation((Delta * Original.GetRotation()).GetNormalized());
			break;
		}
		default:
			return false;
		}

		if (!Result.IsValid())
		{
			return false;
		}
		OutTransform = Result;
		return true;
	}
}
