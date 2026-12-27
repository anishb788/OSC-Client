// SPDX-License-Identifier: GPL-3.0-or-later
#include "screens/HelpContent.h"

namespace helpcontent {

const char* topicTitle(Topic t) {
	switch (t) {
	case Topic::Controls: return "Controls";
	case Topic::Installing: return "Installing apps";
	case Topic::Music: return "Background music";
	case Topic::Troubleshooting: return "Troubleshooting";
	}
	return "";
}

const std::vector<ControlRow>& controlRows() {
	// CONTENT PASS: Increments 10-12 (GameCube controller, Nunchuk and Classic sticks, the controller-family prompts) change this table.
	static const std::vector<ControlRow> rows = {
		{{"Point + A"}, {"A"}, "Select"},
		{{"D-pad"}, {"D-pad"}, "Move between items"},
		{{"B"}, {"B"}, "Back"},
		{{"+"}, {"+", "R"}, "Next page, or scroll down"},
		{{"-"}, {"-", "L"}, "Previous page, or scroll up"},
		{{"1"}, {}, "Play or stop music"},
		{{"HOME"}, {"HOME"}, "Exit (it asks first)"},
	};
	return rows;
}

namespace {
using K = BlockKind;

std::vector<Block> controls() {
	return {
		{K::Para, "Point the Wii Remote at the screen and press A, or use the D-pad to move and A to select."},
		{K::Table, ""},
		{K::Note, "A USB keyboard can type in Search."},
	};
}

std::vector<Block> installing() {
	return {
		{K::Heading, "Downloading an app"},
		{K::Para, "Open an app from Home, a list or Search, then press Download. The app is saved on your SD card or USB drive. "
		          "Downloads go on in the background, so you can keep browsing."},
		{K::Heading, "Updating"},
		{K::Para, "When a newer version is out, the app's page shows Update. My apps lists these apps under Updates. "
		          "Update all, at the bottom right, queues the updates."},
		{K::Heading, "Questions before a download"},
		{K::Para, "OpenShop asks first for an app that can change your Wii's system memory, an app marked deprecated, or an app "
		          "not made for your console. For that last kind the app's page says Download anyway, and the question's button says Install anyway "
		          "(Update anyway for an update). Cancel is selected first."},
		{K::Para, "It also asks before it puts files in a folder that is already on your card and doesn't belong to an app it installed, "
		          "or before it adds folders the shop didn't list. Update all asks one question first if some of the apps "
		          "need a memory, deprecated or console question. The folder questions can still come up one at a time while the updates run."},
		{K::Heading, "Replacing an app that uses the same folder"},
		{K::Para, "Sometimes a new app uses the same folder as an app you already installed. OpenShop then asks \"Replace\" once for "
		          "each old app. The question names the old app and the folder the two apps share."},
		{K::Para, "If you choose Replace, the old app is removed completely, including any saves or settings in its folders, but only "
		          "after the new app has been downloaded and checked. If you choose Cancel, or the download fails, nothing is removed."},
		{K::Para, "Update all skips an app like this and says why. Open the app and press Update to be asked."},
		{K::Heading, "The Downloads screen"},
		{K::Para, "The Downloads button (the download arrow) in the top bar opens it. It lists what is downloading under Now, what is waiting "
		          "under Up next, and what has ended under Finished. "
		          "Cancel stops a running download. Remove takes a waiting one off the list. Retry tries a failed one again. "
		          "Clear finished empties the Finished list."},
		{K::Heading, "Where apps go"},
		{K::Para, "OpenShop shows and installs apps on one device at a time: the SD card, or the USB drive when there's no SD card. "
		          "Settings > Show apps on overrides this, and OpenShop remembers your choice. "
		          "Apps on the other device are not listed. The questions before a download say where it goes, "
		          "for example \"Installs to: SD card\"."},
		{K::Para, "You can't switch while a download is waiting or running. If the USB drive isn't plugged in when OpenShop starts, "
		          "it uses the SD card, and a Wii with no SD card uses the USB drive. "
		          "Plugging a drive in later has no effect until you restart OpenShop."},
		{K::Heading, "Deleting an app"},
		{K::Para, "Open the app's page, from My apps or anywhere in the shop, and press Delete. OpenShop asks first, and Cancel is selected."},
		{K::Para, "For apps that may have saved files, a second question asks how much to delete. \"Only what OpenShop installed\" keeps "
		          "your saves and settings. \"Everything in the app's folder\" deletes them too, and they can't be recovered."},
		{K::Para, "An app listed in My apps under \"Not in the Open Shop Channel catalog\" can only be deleted. OpenShop didn't "
		          "install it, so it deletes the whole folder after asking."},
		{K::Heading, "If something goes wrong"},
		{K::Para, "A failed download shows Failed and a short reason on the Downloads screen, and Try again on the app's page. "
		          "Select the failed row to read the full reason. When a message says \"Nothing was changed\", your card is as it was. "
		          "Troubleshooting explains the common messages."},
	};
}

std::vector<Block> music() {
	return {
		{K::Para, "OpenShop can play your own music while you browse. Put .mp3 or .ogg files in the music folder (apps/OpenShop/music on your "
		          "SD card or USB drive). A bgm.mp3 or bgm.ogg next to boot.dol also works and comes first. OpenShop uses up to 200 tracks."},
		{K::Para, "OpenShop looks for music when it starts. A file you add later is found the next time you start OpenShop."},
		{K::Para, "Keep each file at 16 MB or smaller. A larger file plays straight from the card or drive and can cause crackling and lag."},
		{K::Heading, "The Music screen"},
		{K::Para, "Open Settings, then Music. The track name is at the top. Press the name, or the list button beside it, to pick another "
		          "track."},
		{K::Para, "The three buttons go to the previous track, play or stop, and go to the next track. Playing again carries on "
		          "where it stopped."},
		{K::Para, "The play-mode button switches between In order, Shuffle and Repeat one. In order plays the tracks one after another, "
		          "Shuffle plays each once in a random order, and Repeat one plays the same track again."},
		{K::Para, "The Music and Sound effects sliders set each volume from 0 to 10. Drag a slider, press - or +, or select it and press "
		          "left or right."},
		{K::Heading, "Button 1"},
		{K::Para, "Press 1 on the Wii Remote on any screen to play or stop the music. OpenShop remembers your choice."},
		{K::Para, "The music pauses while the exit question is open, and carries on if you cancel."},
		{K::Heading, "No music file"},
		{K::Para, "Without music, everything on the Music screen except Sound effects is greyed out, and button 1 does nothing."},
	};
}

std::vector<Block> troubleshooting() {
	return {
		{K::Heading, "The Wii isn't connected to the internet"},
		{K::Para, "Check your connection in the Wii's settings, then press the Refresh button (the circular arrows) in the top bar. While OpenShop can't reach the shop "
		          "it shows Offline and the date of the catalog it saved."},
		{K::Heading, "Could not load the catalog"},
		{K::Para, "This appears when OpenShop starts, can't reach the shop and has no saved copy of the catalog. Check your connection and press Retry. "
		          "If a saved copy exists, OpenShop opens with it and shows Offline instead."},
		{K::Heading, "Couldn't refresh"},
		{K::Para, "Refresh didn't work, so OpenShop keeps the catalog it already had and says when that copy is from. Try again later."},
		{K::Heading, "The shop's file doesn't match its listing right now"},
		{K::Para, "The shop's file for this app and its listing disagree for the moment. This usually clears up when the shop "
		          "catches up. Wait a while, then try again. If you need the app now, turning off Check downloads installs the file anyway."},
		{K::Heading, "The download was damaged"},
		{K::Para, "The file that arrived wasn't the one expected, often after a poor connection. Press Try again."},
		{K::Heading, "No SD card or USB drive found"},
		{K::Para, "OpenShop needs one to save apps. Put the card in or plug in the drive, then start OpenShop again."},
		{K::Heading, "Not enough space"},
		{K::Para, "The message says how much the app needs and how much is free. Delete apps you don't use, or other files, "
		          "then try again."},
		{K::Heading, "Couldn't write to the SD card"},
		{K::Para, "The card may be full, locked or removed. Check the lock switch on the card and free some space, then try again."},
		{K::Heading, "<App> also keeps files in a folder this app needs"},
		{K::Para, "Delete that app first, then try again. Nothing was changed."},
		{K::Heading, "<App> can't be removed completely"},
		{K::Para, "Replacing is only done when OpenShop installed every folder and file of the old app and no other app shares them. "
		          "Delete the old app yourself (it asks first), then download the new one. A message about a name being too long to show "
		          "means the same: delete the other app first, then try again. Nothing was changed."},
		{K::Heading, "An earlier install was interrupted"},
		{K::Para, "Restart OpenShop. It finishes or undoes the install when it starts. Until then, the download or delete fails with this message."},
		{K::Heading, "Can't be installed"},
		{K::Para, "The shop's information for this app is incomplete, or the app is too large. There is nothing to change on "
		          "your side. Try again after the next Refresh."},
		{K::Heading, "This app's download couldn't be unpacked"},
		{K::Para, "The shop's file for this app is faulty. Try again later."},
		{K::Heading, "Music isn't playing"},
		{K::Para, "Check that your files are .mp3 or .ogg in the music folder, or bgm.mp3 or bgm.ogg in the OpenShop folder, then start "
		          "OpenShop again. Press 1 to play the music, and check that the Music volume isn't at 0."},
		{K::Heading, "Text is hard to read"},
		{K::Para, "Open Settings and set Text size to Large. The new size is used the next time you start OpenShop."},
		{K::Heading, "My settings are forgotten"},
		{K::Para, "Settings are saved when you leave Settings or exit OpenShop. They go in a file in the OpenShop folder. "
		          "If the card is locked or full they can't be saved, and your choices last only until you exit."},
		{K::Heading, "Leaving while a download runs"},
		{K::Para, "OpenShop asks whether to stop the downloads and exit. It may then show \"Finishing up\" for a moment. "
		          "Please wait, and don't turn off your console or remove the card until it is done."},
	};
}
} // namespace

const std::vector<Block>& topicBlocks(Topic t) {
	static const std::vector<Block> all[kTopicCount] = {controls(), installing(), music(), troubleshooting()};
	return all[(int)t];
}

} // namespace helpcontent
