#include <SDL.h>

#include "App.h"
#include "platform/Platform.h"

int main(int argc, char* argv[]) {
	App app;
	if (!app.init(argc, argv)) return 1;
	app.run();
	app.shutdown();
	// The Power button (or a dev trigger) asked for a power-off: everything is torn down and the log is closed, so this is the last thing that runs.
	// A Reset / HOME exit just returns to the loader.
	// A Power press that came in after the main loop ended (during the teardown) counts too.
	const bool latePower = platform::takeSystemRequest() == platform::SystemRequest::PowerOff;
	if (latePower || (app.exitKind() == quitflow::Kind::PowerOff && app.exitPending())) platform::powerOff();
	return 0;
}
