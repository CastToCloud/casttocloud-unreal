// Copyright Cast To Cloud 2024-2026. All Rights Reserved.

#include "CtcAnalyticsBackgroundSubsystem.h"

#include <AutomationBlueprintFunctionLibrary.h>
#include <Components/SceneCaptureComponent2D.h>
#include <Dom/JsonObject.h>
#include <Editor.h>
#include <Engine/Level.h>
#include <Engine/LevelBounds.h>
#include <Engine/SceneCapture2D.h>
#include <Engine/TextureRenderTarget2D.h>
#include <Engine/World.h>
#include <Engine/WorldInitializationValues.h>
#include <Framework/MultiBox/MultiBoxBuilder.h>
#include <Framework/Notifications/NotificationManager.h>
#include <HttpModule.h>
#include <IImageWrapper.h>
#include <IImageWrapperModule.h>
#include <ISinglePropertyView.h>
#include <Interfaces/IHttpRequest.h>
#include <Interfaces/IHttpResponse.h>
#include <Misc/ScopedSlowTask.h>
#include <Modules/ModuleManager.h>
#include <PropertyEditorModule.h>
#include <Runtime/Launch/Resources/Version.h>
#include <Serialization/JsonReader.h>
#include <Serialization/JsonSerializer.h>
#include <Serialization/JsonWriter.h>
#include <TextureResource.h>
#include <Widgets/Notifications/SNotificationList.h>
#include <WorldPartition/WorldPartition.h>
#include <WorldPartition/WorldPartitionMiniMap.h>
#include <WorldPartition/WorldPartitionMiniMapHelper.h>

#include "CtcAnalyticsEditorModule.h"
#include "CtcAnalyticsLog.h"
#include "CtcSharedDefines.h"
#include "CtcSharedHelpers.h"
#include "CtcSharedSettings.h"

static FAutoConsoleCommand UploadBackground(
	TEXT("CastToCloud.Analytics.UploadBackground"),
	TEXT(""),
	FConsoleCommandWithArgsDelegate::CreateLambda(
		[](const TArray<FString>& Args)
		{
			if (Args.Num() == 0)
			{
				GEditor->GetEditorSubsystem<UCtcAnalyticsBackgroundSubsystem>()->UploadBackground();
			}
			else if (Args.Num() == 1)
			{
				GEditor->GetEditorSubsystem<UCtcAnalyticsBackgroundSubsystem>()->UploadBackground(Args[0]);
			}
			else
			{
				UE_LOG(LogCtcAnalytics, Error, TEXT("UploadBackground - invalid number of arguments"));
			}
		}
	)
);

void UCtcAnalyticsBackgroundSubsystem::UploadBackground()
{
	UploadBackground(BackgroundName);
}

void UCtcAnalyticsBackgroundSubsystem::UploadBackground(const FString& InName)
{
	UWorld* World = CastToCloudSharedHelpers::GetCurrentWorld();

	const FBox Bounds = GetWorldBounds(World);
	if (!Bounds.IsValid)
	{
		UE_LOG(LogCtcAnalytics, Error, TEXT("UploadBackground - no bounds found for the current map"));
		return;
	}

	const TMap<FString, FString> UploadUrls = UploadBackgroundMetadata(World, Bounds, InName);

	const FVector TileSize = Bounds.GetSize() / FVector(BackgroundGridSize, BackgroundGridSize, 1);

	FScopedSlowTask SlowTask(BackgroundGridSize * BackgroundGridSize, INVTEXT("Uploading background"));
	SlowTask.MakeDialog();

	bool bSuccess = true;
	for (int32 Y = 0; Y < BackgroundGridSize; Y++)
	{
		for (int32 X = 0; X < BackgroundGridSize; X++)
		{
			SlowTask.EnterProgressFrame();

			const FVector TileMin = Bounds.Min + TileSize * FVector(X, Y, 0);
			const TArray<uint8> ImageData = GetCaptureImageData(World, FBox(TileMin, TileMin + TileSize));

			const FString Tile = FString::Printf(TEXT("%d-%d"), X, Y);
			const FString* UploadUrl = UploadUrls.Find(Tile);
			bSuccess &= UploadUrl && UploadBackgroundImage(*UploadUrl, ImageData);
		}
	}

	FText NotificationTitle = INVTEXT("Background Upload");
	FNotificationInfo Info(NotificationTitle);
	Info.bUseSuccessFailIcons = true;
	Info.bFireAndForget = true;
	Info.FadeOutDuration = 5.0f;
	Info.ExpireDuration = 5.0f;

	if (bSuccess)
	{
		Info.HyperlinkText = INVTEXT("View in dashboard");
		Info.Hyperlink = FSimpleDelegate::CreateLambda(
			[]()
			{
				const UCtcSharedSettings* SharedSettings = GetDefault<UCtcSharedSettings>();
				const FString NewApiKeyRedirect = FString::Printf(TEXT("%s/organizations?redirectTo=/organizations/[slug]/explore-events"), *SharedSettings->DashboardUrl);
				FPlatformProcess::LaunchURL(*NewApiKeyRedirect, nullptr, nullptr);
			}
		);
		Info.SubText = INVTEXT("Upload successful.");
	}
	else
	{
		Info.SubText = INVTEXT("Upload failed. See the Output Log for the response.");
	}

	TSharedPtr<SNotificationItem> Notification = FSlateNotificationManager::Get().AddNotification(Info);
	Notification->SetCompletionState(bSuccess ? SNotificationItem::CS_Success : SNotificationItem::CS_Fail);
}

void UCtcAnalyticsBackgroundSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);

	FWorldDelegates::OnPostWorldInitialization.AddUObject(this, &UCtcAnalyticsBackgroundSubsystem::OnPostWorldInitialization);
	FCtcAnalyticsEditorModule::OnBuildGameplayEventsMenu.AddUObject(this, &UCtcAnalyticsBackgroundSubsystem::OnBuildGameplayEventsMenu);
}

void UCtcAnalyticsBackgroundSubsystem::OnBuildGameplayEventsMenu(FMenuBuilder& MenuBuilder)
{
	const FName BackgroundNameProperty = GET_MEMBER_NAME_CHECKED(UCtcAnalyticsBackgroundSubsystem, BackgroundName);

	FSinglePropertyParams Params;
	Params.NamePlacement = EPropertyNamePlacement::Hidden;
	Params.bHideResetToDefault = true;

	FPropertyEditorModule& PropertyEditorModule = FModuleManager::LoadModuleChecked<FPropertyEditorModule>("PropertyEditor");
	const TSharedPtr<ISinglePropertyView> SinglePropertyView = PropertyEditorModule.CreateSingleProperty(this, BackgroundNameProperty, Params);

	MenuBuilder.AddWidget(SinglePropertyView.ToSharedRef(), INVTEXT("Background Name"), true);

	const FName BackgroundGridSizeProperty = GET_MEMBER_NAME_CHECKED(UCtcAnalyticsBackgroundSubsystem, BackgroundGridSize);
	const TSharedPtr<ISinglePropertyView> GridSizePropertyView = PropertyEditorModule.CreateSingleProperty(this, BackgroundGridSizeProperty, Params);

	MenuBuilder.AddWidget(GridSizePropertyView.ToSharedRef(), INVTEXT("Background Grid Size"), true);

	// clang-format off
	MenuBuilder.AddMenuEntry(
		INVTEXT("Upload Background"),
		INVTEXT("Uploads a top-down capture of the current map as a background"),
		FSlateIcon(),
		FUIAction(FExecuteAction::CreateUObject(this, &UCtcAnalyticsBackgroundSubsystem::UploadBackground))
	);
	// clang-format on
}

void UCtcAnalyticsBackgroundSubsystem::OnPostWorldInitialization(UWorld* World, const FWorldInitializationValues IVS)
{
	if (World->WorldType != EWorldType::Editor)
	{
		return;
	}

	BackgroundName = World->GetMapName();
}

TMap<FString, FString> UCtcAnalyticsBackgroundSubsystem::UploadBackgroundMetadata(UWorld* World, const FBox Bounds, const FString& Name)
{
	TSharedRef<FJsonObject> PayloadObject = MakeShared<FJsonObject>();
	PayloadObject->SetNumberField(TEXT("startX"), Bounds.Min.X);
	PayloadObject->SetNumberField(TEXT("startY"), Bounds.Min.Y);
	PayloadObject->SetNumberField(TEXT("startZ"), Bounds.Min.Z);
	PayloadObject->SetNumberField(TEXT("endX"), Bounds.Max.X);
	PayloadObject->SetNumberField(TEXT("endY"), Bounds.Max.Y);
	PayloadObject->SetNumberField(TEXT("endZ"), Bounds.Max.Z);
	PayloadObject->SetNumberField(TEXT("gridSize"), BackgroundGridSize);
	PayloadObject->SetStringField(TEXT("engineVersion"), FString::Printf(TEXT("%d.%d.%d"), ENGINE_MAJOR_VERSION, ENGINE_MINOR_VERSION, ENGINE_PATCH_VERSION));
	PayloadObject->SetStringField(TEXT("assetPath"), *CastToCloudSharedHelpers::GetWorldPackage(World));
	PayloadObject->SetStringField(TEXT("assetName"), Name);

	FString JsonString;
	TSharedRef<TJsonWriter<>> Writer = TJsonWriterFactory<>::Create(&JsonString);
	ensure(FJsonSerializer::Serialize(PayloadObject, Writer));

	const UCtcSharedSettings* Settings = GetDefault<UCtcSharedSettings>();

	FHttpRequestRef Request = FHttpModule::Get().CreateRequest();
	Request->SetVerb(TEXT("POST"));
	Request->SetURL(Settings->ApiUrl / TEXT("events/gameplay/upload-background"));
	Request->SetHeader(TEXT("X-API-Key"), Settings->DeveloperApiKey);
	Request->SetHeader(TEXT("Content-Type"), TEXT("application/json"));
	Request->SetContentAsString(JsonString);

	Request->ProcessRequestUntilComplete();

	FHttpResponsePtr Response = Request->GetResponse();
	const bool bSuccess = Response && EHttpResponseCodes::IsOk(Response->GetResponseCode());
	if (!bSuccess)
	{
		const FString Reason = Response ? Response->GetContentAsString() : TEXT("Unknown");
		UE_LOG(LogCtcAnalytics, Error, TEXT("UploadBackground - upload failed. Response: %s"), *Reason);
		return {};
	}

	TSharedPtr<FJsonObject> ResponseObject;
	TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(Response->GetContentAsString());

	TMap<FString, FString> UploadUrls;
	if (FJsonSerializer::Deserialize(Reader, ResponseObject))
	{
		const TSharedPtr<FJsonObject> UploadUrlsObject = ResponseObject->GetObjectField(TEXT("uploadUrls"));
		for (const auto& [Tile, UploadUrl] : UploadUrlsObject->Values)
		{
			UploadUrls.Add(*Tile, UploadUrl->AsString());
		}
	}

	return UploadUrls;
}

bool UCtcAnalyticsBackgroundSubsystem::UploadBackgroundImage(const FString& UploadUrl, const TArray<uint8> ImageData) const
{
	FHttpRequestRef Request = FHttpModule::Get().CreateRequest();
	Request->SetVerb(TEXT("PUT"));
	Request->SetURL(UploadUrl);
	Request->SetHeader(TEXT("Content-Type"), TEXT("image/jpeg"));
	Request->SetContent(ImageData);

	Request->ProcessRequestUntilComplete();

	FHttpResponsePtr Response = Request->GetResponse();
	const bool bSuccess = Response && EHttpResponseCodes::IsOk(Response->GetResponseCode());
	if (!bSuccess)
	{
		const FString Reason = Response ? Response->GetContentAsString() : TEXT("Unknown");
		UE_LOG(LogCtcAnalytics, Error, TEXT("UploadBackground - image upload failed. Response: %s"), *Reason);
	}

	return bSuccess;
}

FBox UCtcAnalyticsBackgroundSubsystem::GetWorldBounds(UWorld* World) const
{
	if (const UWorldPartition* WorldPartition = World->GetWorldPartition())
	{
		const AWorldPartitionMiniMap* MiniMap = FWorldPartitionMiniMapHelper::GetWorldPartitionMiniMap(World);
		return MiniMap ? MiniMap->GetMiniMapWorldBounds() : WorldPartition->GetRuntimeWorldBounds();
	}
	else
	{
		FBox Bounds = FBox(ForceInit);
		for (const ULevel* Level : World->GetLevels())
		{
			Bounds += ALevelBounds::CalculateLevelBounds(Level);
		}

		return Bounds;
	}
}

TArray<uint8> UCtcAnalyticsBackgroundSubsystem::GetCaptureImageData(UWorld* World, const FBox Bounds) const
{
#if UE_VERSION_NEWER_THAN_OR_EQUAL(5, 6, 0)
	const FVector ImageUp = FVector::BackwardVector;
	const FVector2D ImageWorldSize(Bounds.GetSize().Y, Bounds.GetSize().X);
#else
	const FVector ImageUp = FVector::LeftVector;
	const FVector2D ImageWorldSize(Bounds.GetSize().X, Bounds.GetSize().Y);
#endif

	constexpr int32 TileResolution = 2048;
	const double PixelsPerUnit = TileResolution / ImageWorldSize.GetMax();
	const int32 SizeX = FMath::Max<int32>(1, FMath::RoundToInt(ImageWorldSize.X * PixelsPerUnit));
	const int32 SizeY = FMath::Max<int32>(1, FMath::RoundToInt(ImageWorldSize.Y * PixelsPerUnit));

	UAutomationBlueprintFunctionLibrary::FinishLoadingBeforeScreenshot();

	UTextureRenderTarget2D* RenderTarget = NewObject<UTextureRenderTarget2D>();
	RenderTarget->TargetGamma = 2.2f;
	RenderTarget->InitCustomFormat(SizeX, SizeY, PF_B8G8R8A8, false);
	RenderTarget->UpdateResourceImmediate(true);

	FActorSpawnParameters SpawnInfo;
	SpawnInfo.ObjectFlags |= RF_Transient;
	SpawnInfo.bTemporaryEditorActor = true;
	SpawnInfo.bHideFromSceneOutliner = true;
	const FVector CaptureLocation(Bounds.GetCenter().X, Bounds.GetCenter().Y, Bounds.Max.Z);
	const FRotator CaptureRotation = FRotationMatrix::MakeFromXZ(FVector::DownVector, ImageUp).Rotator();
	ASceneCapture2D* CaptureActor = World->SpawnActor<ASceneCapture2D>(CaptureLocation, CaptureRotation, SpawnInfo);

	USceneCaptureComponent2D* CaptureComponent = CaptureActor->GetCaptureComponent2D();
	CaptureComponent->TextureTarget = RenderTarget;
	CaptureComponent->ProjectionType = ECameraProjectionMode::Orthographic;
	CaptureComponent->OrthoWidth = ImageWorldSize.X;
	CaptureComponent->CaptureSource = SCS_BaseColor;
	CaptureComponent->bCaptureEveryFrame = false;
	CaptureComponent->bCaptureOnMovement = false;
	CaptureComponent->ShowFlags.Lighting = false;
	CaptureComponent->ShowFlags.Atmosphere = false;
	CaptureComponent->ShowFlags.PostProcessing = false;
	CaptureComponent->ShowFlags.AntiAliasing = false;
	CaptureComponent->ShowFlags.Fog = false;
	CaptureComponent->ShowFlags.VolumetricFog = false;
	CaptureComponent->ShowFlags.DynamicShadows = false;
	CaptureComponent->ShowFlags.SkyLighting = false;

	CaptureComponent->CaptureScene();

	TArray<FColor> ColorData;
	RenderTarget->GameThread_GetRenderTargetResource()->ReadPixels(ColorData);

	World->DestroyActor(CaptureActor);

	IImageWrapperModule* ImageWrapperModule = FModuleManager::GetModulePtr<IImageWrapperModule>(FName("ImageWrapper"));
	TSharedPtr<IImageWrapper> ImageWrapper = ImageWrapperModule->CreateImageWrapper(EImageFormat::JPEG);
	ImageWrapper->SetRaw(ColorData.GetData(), ColorData.GetAllocatedSize(), SizeX, SizeY, ERGBFormat::BGRA, 8);

	TArray64<uint8> RawImageData = ImageWrapper->GetCompressed();

	TArray<uint8> ImageData;
	ImageData.Append(RawImageData.GetData(), RawImageData.Num());

	return ImageData;
}
