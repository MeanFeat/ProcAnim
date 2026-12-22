#include "MotionTrailHeatmap.h"

#include "PASettings.h"
#include "ProcAnim.h"

namespace MotionTrailSmoothing
{
	namespace
	{
		constexpr FLinearColor TrailColor(0.0f, 1.0f, 1.0f);
		constexpr FLinearColor Slow(0.0f, 0.3f, 1.0f);
		constexpr FLinearColor Medium(1.0f, 1.0f, 0.0f);
		constexpr FLinearColor Fast(1.0f, 0.0f, 0.0f);

		FLinearColor RelativeColor(const double Relative)
		{
			const float Amount = static_cast<float>(FMath::Clamp(Relative, -1.0, 1.0));
			return Amount < 0.0f ? FMath::Lerp(Medium, Slow, -Amount) : FMath::Lerp(Medium, Fast, Amount);
		}

		FLinearColor DotProductColor(double DotProduct)
		{
			if (DotProduct < 0.0)
			{
				return Fast;
			}
			return FMath::Lerp(Slow, TrailColor, static_cast<float>(FMath::Clamp(1.0 - DotProduct, 0.0, 1.0)));
		}
	}

	FSpacingHeatmap MakeSpacingHeatmap(const TArray<FPoint>& Points, const bool bLoop, const ESpacingHeatmap Mode)
	{
		FSpacingHeatmap Result;
		const int32 PointCount = Points.Num();
		Result.bHasClosingSegment = bLoop && PointCount > 2
			&& (Points.Last().Position - Points[0].Position).SizeSquared() > FMath::Square(0.01);
		const int32 SegmentCapacity = FMath::Max(0, PointCount - 1) + (Result.bHasClosingSegment ? 1 : 0);
		TArray<double> Lengths;
		TArray<FVector> Directions;
		Lengths.Reserve(SegmentCapacity);
		Directions.Reserve(SegmentCapacity);
		const auto AddSegment = [&Lengths, &Directions](const FVector& A, const FVector& B)
		{
			const FVector Delta = B - A;
			const double Length = Delta.Size();
			Lengths.Add(FMath::IsFinite(Length) ? Length : 0.0);
			Directions.Add(Delta.GetSafeNormal());
		};
		for (int32 Index = 1; Index < PointCount; ++Index)
		{
			AddSegment(Points[Index - 1].Position, Points[Index].Position);
		}
		if (Result.bHasClosingSegment)
		{
			AddSegment(Points.Last().Position, Points[0].Position);
		}

		const int32 Count = Lengths.Num();
		Result.SegmentColors.Reserve(Count);
		if (Mode == ESpacingHeatmap::Off)
		{
			Result.SegmentColors.Init(TrailColor, Count);
			return Result;
		}
		if (Count == 0)
		{
			return Result;
		}
		double Average = 0.0;
		double Minimum = Lengths[0];
		double Maximum = Lengths[0];
		for (const double Length : Lengths)
		{
			Average += Length / Count;
			Minimum = FMath::Min(Minimum, Length);
			Maximum = FMath::Max(Maximum, Length);
		}
		
		const int32 NeighborRange = FProcAnimModule::PASettings->HeatMapNeighbourCount;
		for (int32 Index = 0; Index < Count; ++Index)
		{
			const double Length = Lengths[Index];
			double Relative = 0.0;
			if (Mode == ESpacingHeatmap::Global && Minimum < Maximum)
			{
				if (Length < Average && Average > Minimum)
				{
					Relative = -(Average - Length) / (Average - Minimum);
				}
				else if (Length > Average && Maximum > Average)
				{
					Relative = (Length - Average) / (Maximum - Average);
				}
			}
			else if (Mode == ESpacingHeatmap::Neighbors && Count > NeighborRange * 2)
			{
				double NeighborSum = 0.0;
				int32 NeighborCount = 0;
				for (int32 Offset = -NeighborRange; Offset <= NeighborRange; ++Offset)
				{
					if (Offset == 0 || !Lengths.IsValidIndex((Index + Offset + Count) % Count))
					{
						continue;
					}
					NeighborCount++;
					const int32 NeighborIndex = (Index + Offset + Count) % Count;
					NeighborSum += Lengths[NeighborIndex];
				}
				const double Baseline = NeighborCount > 0 ? NeighborSum / static_cast<double>(NeighborCount) + DBL_EPSILON : DBL_EPSILON;
				const float Sensitivity = FProcAnimModule::PASettings->HeatMapSensitivity;
				Relative = ((Length - Baseline) / Baseline) * Sensitivity;
			}
			if (Mode == ESpacingHeatmap::DotProduct)
			{
				const double Sensitivity = FProcAnimModule::PASettings->HeatMapSensitivity;
				const double PreviousDotProduct = FVector::DotProduct(Directions[(Index + Count - 1) % Count], Directions[Index]);
				const double NextDotProduct = FVector::DotProduct(Directions[Index], Directions[(Index + 1) % Count]);
				const double AverageDotProduct = (PreviousDotProduct + NextDotProduct) / 2.0;
				Relative = FMath::Lerp(-1.0, 1.0, (-AverageDotProduct + 1) * Sensitivity);
			}
			FLinearColor Color = RelativeColor(Relative);
			Result.SegmentColors.Add(Color);
		}
		return Result;
	}
}
