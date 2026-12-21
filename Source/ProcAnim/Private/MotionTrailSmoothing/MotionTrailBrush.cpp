#include "MotionTrailBrush.h"

namespace MotionTrailSmoothing
{
	namespace
	{
		bool IsFinite(const FVector& V)
		{
			return FMath::IsFinite(V.X) && FMath::IsFinite(V.Y) && FMath::IsFinite(V.Z);
		}

		bool IsValidBrush(const FBrush& Brush)
		{
			if (!IsFinite(Brush.Center) || !FMath::IsFinite(Brush.InnerRadius)
				|| !FMath::IsFinite(Brush.Radius) || Brush.InnerRadius < 0.0
				|| Brush.Radius <= 0.0 || Brush.InnerRadius > Brush.Radius)
			{
				return false;
			}
			switch (Brush.Falloff)
			{
			case EFalloffProfile::Gaussian:
			case EFalloffProfile::Linear:
			case EFalloffProfile::Absolute:
				return true;
			default:
				return false;
			}
		}

		bool IsValid(const TArray<FPoint>& Points, const FBrush& Brush)
		{
			if (!IsValidBrush(Brush))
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

	}

	double Weight(const FVector& Position, const FBrush& Brush)
	{
		if (!IsValidBrush(Brush) || !IsFinite(Position))
		{
			return 0.0;
		}

		const double Distance = FVector::Distance(Position, Brush.Center);
		if (Distance >= Brush.Radius)
		{
			return 0.0;
		}
		if (Brush.Falloff == EFalloffProfile::Absolute || Distance <= Brush.InnerRadius)
		{
			return 1.0;
		}

		const double T = (Distance - Brush.InnerRadius) / (Brush.Radius - Brush.InnerRadius);
		if (Brush.Falloff == EFalloffProfile::Linear)
		{
			return 1.0 - T;
		}

		const double EdgeValue = FMath::Exp(-4.5);
		return (FMath::Exp(-4.5 * T * T) - EdgeValue) / (1.0 - EdgeValue);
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

	bool Erase(TArray<FPoint>& AlteredPoints, TArray<FPoint>& OriginalPoints, const FBrush& Brush, const double Strength)
	{
		if (!IsValid(AlteredPoints, Brush) || !FMath::IsFinite(Strength) || Strength < 0.0 || Strength > 1.0)
		{
			return false;
		}
		
		for (int32 Index = 0; Index < AlteredPoints.Num(); ++Index)
		{
			const FVector Target = OriginalPoints[Index].Position;
			AlteredPoints[Index].Position = FMath::Lerp(AlteredPoints[Index].Position, Target, Strength * Weight(AlteredPoints[Index].Position, Brush));
		}
		return true;
	}

	bool Smooth(TArray<FPoint>& Points, const FBrush& Brush, const double Strength, const bool bLoop)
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
		const bool bDuplicatedSeam = bLoop && (Original[0].Position - Original.Last().Position).SizeSquared() <= FMath::Square(0.01);
		for (int32 Index = 0; Index < Points.Num(); ++Index)
		{
			if (Original[Index].bLocked || (!bLoop && (Index == 0 || Index == Points.Num() - 1)))
			{
				continue;
			}
			int32 Previous = (Index + Points.Num() - 1) % Points.Num();
			int32 Next = (Index + 1) % Points.Num();
			if (bDuplicatedSeam && (Index == 0 || Index == Points.Num() - 1))
			{
				Previous = Points.Num() - 2;
				Next = 1;
			}
			const FVector Target = (Original[Previous].Position + Original[Next].Position) * 0.5;
			Points[Index].Position = FMath::Lerp(Original[Index].Position, Target,Strength * Weight(Original[Index].Position, Brush));
		}
		return true;
	}
}
