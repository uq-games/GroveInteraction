#include "Modules/ModuleManager.h"
#if WITH_EDITOR
#include "GameDelegates.h"
#include "HAL/FileManager.h"
#include "Misc/PackageName.h"
#endif

class FGroveModule final : public IModuleInterface
{
#if WITH_EDITOR
 void StartupModule() override
 {
    FGameDelegates::Get().GetModifyCookDelegate().AddRaw(this,&FGroveModule::IncludeLibrary);
 }
 void ShutdownModule() override { FGameDelegates::Get().GetModifyCookDelegate().RemoveAll(this); }
 void IncludeLibrary(TConstArrayView<const ITargetPlatform*>,TArray<FName>& Packages,TArray<FName>&)
 {
    FString Folder;
    if(!FPackageName::TryConvertLongPackageNameToFilename(FString(TEXT("/GroveInteraction/")),Folder))return;
    TArray<FString> Files;
    IFileManager::Get().FindFilesRecursive(Files,*Folder,TEXT("*.uasset"),true,false);
    for(auto& File:Files){
      FString Name;
      if(FPackageName::TryConvertFilenameToLongPackageName(File,Name))Packages.AddUnique(FName(*Name));
    }
 }
#endif
};
IMPLEMENT_MODULE(FGroveModule, GroveInteraction)
