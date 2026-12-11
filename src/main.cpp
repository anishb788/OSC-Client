#include <SDL.h>

#include <memory>

#include "App.h"
#include "platform/Platform.h"

int main(int argc, char* argv[]) {
	// On the heap so that its destruction is an explicit, logged step (App::destroy) and not something that happens when main() returns.
	auto app = std::make_unique<App>();
	if (!app->init(argc, argv)) {
		// A failed start still ends in libogc's WPAD_Shutdown (its reset function), so the same Wiimote step as in App::handOver runs first (no log: it may not be open).
		platform::disconnectAndShutdownWiimotes(platform::probeWiimotes(), 500, 1000);
		return 1;
	}
	app->run();
	app->shutdown(); // does not return when a detached install worker is still running: it hands over itself
	// What shutdown() decided (quitflow::planExit): destroy the App or not, and how to hand over. Read before the App goes.
	const quitflow::ExitPlan plan = app->exitPlan();
	if (plan.destroyApp) App::destroy(app);
	// Polled as late as possible, so a Power press during the destruction above is not lost. A Power press that came in after the main loop ended
	// (during the teardown) counts like one that started the exit.
	const bool latePower = platform::takeSystemRequest() == platform::SystemRequest::PowerOff;
	App::handOver(latePower ? quitflow::End::PowerOff : plan.end); // a power-off never returns on the Wii; otherwise it returns and main() returns, so the standard exit() runs
	return 0;
}
