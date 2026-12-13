// Copyright Cast To Cloud 2024-2026. All Rights Reserved.

#pragma once

#include "CtcAnalyticsEditorViewerData.generated.h"

USTRUCT()
struct FCtcAnalyticsEditorHeatmapPoint
{
	GENERATED_BODY()

	UPROPERTY()
	FVector Position = FVector::ZeroVector;

	UPROPERTY()
	int Count = 0;
};

USTRUCT()
struct FCtcAnalyticsEditorHeatmapPoints
{
	GENERATED_BODY()

	UPROPERTY()
	TArray<FCtcAnalyticsEditorHeatmapPoint> Points;
};
