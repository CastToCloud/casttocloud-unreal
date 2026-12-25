// Copyright Cast To Cloud 2024-2026. All Rights Reserved.

#pragma once

#include <EditorSubsystem.h>

#include "CtcAnalyticsBackgroundSubsystem.generated.h"

UCLASS()
class UCtcAnalyticsBackgroundSubsystem : public UEditorSubsystem
{
	GENERATED_BODY()

public:
	void UploadBackground();
	void UploadBackground(const FString& InName);

private:
	// ~Begin UEditorSubsystem interface
	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	// ~End UEditorSubsystem interface

	/**
	 * Callback executed when the Analytics Editor module wants to build the Gameplay Events Menu
	 */
	void OnBuildGameplayEventsMenu(FMenuBuilder& MenuBuilder);
	/**
	 * Callback executed after a world is initialized
	 */
	void OnPostWorldInitialization(UWorld* World, const FWorldInitializationValues IVS);

	TMap<FString, FString> UploadBackgroundMetadata(UWorld* World, const FBox Bounds, const FString& Name);
	bool UploadBackgroundImage(const FString& UploadUrl, const TArray<uint8> ImageData) const;
	FBox GetWorldBounds(UWorld* World) const;
	TArray<uint8> GetCaptureImageData(UWorld* World, const FBox Bounds) const;

	UPROPERTY()
	FString BackgroundName;

	UPROPERTY(meta = (ClampMin = 1, ClampMax = 8, UIMin = 1, UIMax = 8))
	int32 BackgroundGridSize = 4;
};
