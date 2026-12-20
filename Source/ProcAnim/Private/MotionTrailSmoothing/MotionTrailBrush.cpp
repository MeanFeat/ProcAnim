#include "MotionTrailBrush.h"

namespace MotionTrailSmoothing
{
	namespace
	{
		bool IsFinite(const FVector& V)
		{
			return FMath::IsFinite(V.X) && FMath::IsFinite(V.Y) && FMath::IsFinite(V.Z);
		}

		bool IsValid(const TArray<FPoint>& Points, const FBrush& Brush)
		{
			if (!IsFinite(Brush.Center) || !FMath::IsFinite(Brush.InnerRadius)
				|| !FMath::IsFinite(Brush.Radius) || Brush.InnerRadius < 0.0
				|| Brush.Radius <= 0.0 || Brush.InnerRadius > Brush.Radius)
			{
				return false;
			}
			for (const FPoint& Point : Points)
			{
				if (!IsFinite(Point.Position))
				{
					return false;
				}
			}
			return true;
		}

		double Weight(const FVector& Position, const FBrush& Brush)
		{
			const double Distance = FVector::Distance(Position, Brush.Center);
			if (Distance <= Brush.InnerRadius)
			{
				return 1.0;
			}
			if (Distance >= Brush.Radius)
			{
				return 0.0;
			}
			const double T = (Distance - Brush.InnerRadius) / (Brush.Radius - Brush.InnerRadius);
			return 1.0 - T * T * (3.0 - 2.0 * T);
		}
	}

	TArray<FPoint> MakeOffsetTrail(const TArray<FTransform>& ControlTransforms, const FVector& LocalOffset)
	{
		TArray<FPoint> Points;
		Points.Reserve(ControlTransforms.Num());
		for (const FTransform& Transform : ControlTransforms)
		{
			Points.Add({Transform.TransformPosition(LocalOffset), false});
		}
		return Points;
	}

	bool Smudge(TArray<FPoint>& Points, const FBrush& Brush, const FVector& Delta)
	{
		if (!IsValid(Points, Brush) || !IsFinite(Delta))
		{
			return false;
		}
		for (FPoint& Point : Points)
		{
			if (!Point.bLocked)
			{
				Point.Position += Delta * Weight(Point.Position, Brush);
			}
		}
		return true;
	}

	bool Smooth(TArray<FPoint>& Points, const FBrush& Brush, double Strength, bool bLoop)
	{
		if (!IsValid(Points, Brush) || !FMath::IsFinite(Strength) || Strength < 0.0 || Strength > 1.0)
		{
			return false;
		}
		if (Points.Num() < 3)
		{
			return true;
		}
		const TArray<FPoint> Original = Points;
		for (int32 Index = 0; Index < Points.Num(); ++Index)
		{
			if (Original[Index].bLocked || (!bLoop && (Index == 0 || Index == Points.Num() - 1)))
			{
				continue;
			}
			const int32 Previous = (Index + Points.Num() - 1) % Points.Num();
			const int32 Next = (Index + 1) % Points.Num();
			const FVector Target = (Original[Previous].Position + Original[Next].Position) * 0.5;
			Points[Index].Position = FMath::Lerp(Original[Index].Position, Target,
				Strength * Weight(Original[Index].Position, Brush));
		}
		return true;
	}
}
