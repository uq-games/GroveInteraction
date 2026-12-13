#include "CoreMinimal.h"
#include "Tests/AutomationCommon.h"
#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"
#include "Tests/AutomationEditorCommon.h"
#include "Editor.h"
GROVEINTERACTION_API void GroveQueueFilm(FAutomationTestBase *Test);
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FGroveFilmEditor, "GroveInteraction.ShowPIE",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FGroveFilmEditor::RunTest(const FString &)
{
    for (int i = 0; i < 2; i++)
    {
        ADD_LATENT_AUTOMATION_COMMAND(FStartPIECommand(false));
        ADD_LATENT_AUTOMATION_COMMAND(FWaitLatentCommand(.65f));
        ADD_LATENT_AUTOMATION_COMMAND(FEndPlayMapCommand());
        ADD_LATENT_AUTOMATION_COMMAND(FWaitLatentCommand(.65f));
        ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this] {
            TestTrue(TEXT("PIE clean exit"), GEditor->PlayWorld == nullptr);
            CollectGarbage(RF_NoFlags);
            return true;
        }));
    }
    ADD_LATENT_AUTOMATION_COMMAND(FStartPIECommand(false));
    ADD_LATENT_AUTOMATION_COMMAND(FWaitLatentCommand(.9f));
    GroveQueueFilm(this);
    ADD_LATENT_AUTOMATION_COMMAND(FEndPlayMapCommand());
    ADD_LATENT_AUTOMATION_COMMAND(FWaitLatentCommand(.6f));
    return true;
}
#endif
