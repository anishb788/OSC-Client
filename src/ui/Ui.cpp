#include "ui/Ui.h"

#include <cmath>

#include "audio/Audio.h"

Id makeId(std::string_view s, uint32_t salt) {
	uint32_t h = 2166136261u ^ (salt * 16777619u);
	for (char c : s) { h ^= (uint8_t)c; h *= 16777619u; }
	return h ? h : 1;
}

const Ui::Item* Ui::findPrev(Id id) const {
	for (auto& it : prevItems) if (it.id == id && it.layer == activeLayer) return &it;
	return nullptr;
}

const Ui::Link* Ui::findLink(Id from, uint32_t dir) const {
	for (const Link& l : prevLinks)
		if (l.from == from && (dir & l.dir)) return &l;
	return nullptr;
}

void Ui::beginFrame(const Input& input, float frameDt) {
	in = input;
	dt = frameDt;
	time += frameDt;
	navUnhandled = 0;
	activationUsed = false;

	prevItems.swap(items);
	items.clear();
	prevLinks.swap(links);
	links.clear();
	// A dialog opening or closing changes the live layer. Drop the (now stale) focus, so a resting pointer
	// re-focuses the item under it in item() this very frame. The D-pad default is cleared too: it belonged to
	// the other layer, and the layer that is now live sets its own while drawing this frame.
	if (modal != activeLayer) { activeLayer = modal; clearFocus(); }

	if (!inputEnabled) return;

	// Pointer movement takes over focus (after a small dead zone, so IR jitter
	// does not steal focus from the D-pad).
	bool pointerTakesOver = in.pointerMoved &&
		(usePointer || std::hypot(in.px - anchorX, in.py - anchorY) > 8.0f);
	if (pointerTakesOver) {
		usePointer = true;
		focus = 0;
		for (auto it = prevItems.rbegin(); it != prevItems.rend(); ++it) {
			if (it->layer == activeLayer && it->hit.contains(in.px, in.py)) { focus = it->id; break; }
		}
	} else if (usePointer && !in.pointerValid && !(in.repeat & BTN_DIRS)) {
		focus = 0;
	}

	// D-pad spatial navigation.
	uint32_t dir = in.repeat & BTN_DIRS;
	if (dir) {
		usePointer = false;
		anchorX = in.px;
		anchorY = in.py;
		const Item* cur = findPrev(focus);
		if (cur && !cur->nav) cur = nullptr; // the pointer rested on a pointer-only item: start at the default
		if (!cur) {
			const Item* def = findPrev(defaultFocus);
			if (!def) {
				for (auto& it : prevItems) if (it.layer == activeLayer && it.nav) { def = &it; break; }
			}
			if (def) focus = def->id;
		} else if (const Link* l = findLink(cur->id, dir)) {
			if (l->to && findPrev(l->to)) focus = l->to;
			else navUnhandled = dir;
		} else {
			float cx = cur->r.cx(), cy = cur->r.cy();
			const Item* best = nullptr;
			float bestScore = 1e9f;
			for (auto& it : prevItems) {
				if (it.layer != activeLayer || it.id == cur->id || !it.nav) continue;
				float dx = it.r.cx() - cx, dy = it.r.cy() - cy;
				float along, across;
				// Candidates must be past the current item's edge in that direction.
				if (dir & BTN_RIGHT) { if (it.r.x < cur->r.right() - 4) continue; along = dx; across = dy; }
				else if (dir & BTN_LEFT) { if (it.r.right() > cur->r.x + 4) continue; along = -dx; across = dy; }
				else if (dir & BTN_DOWN) { if (it.r.y < cur->r.bottom() - 4) continue; along = dy; across = dx; }
				else { if (it.r.bottom() > cur->r.y + 4) continue; along = -dy; across = dx; }
				float score = along + std::fabs(across) * 2.2f;
				if (score < bestScore) { bestScore = score; best = &it; }
			}
			if (best) focus = best->id;
			else navUnhandled = dir;
		}
	}

	if (focus != lastFocus && focus != 0) audio::play(audio::Sfx::Hover);
	lastFocus = focus;
}

bool Ui::item(Id id, Rect r, Rect hit) {
	bool silent = silenceNext;
	silenceNext = false;
	items.push_back({id, r, hit, layer, !pointerOnly});
	pointerOnly = false;
	bool interactive = inputEnabled && layer == activeLayer;

	// Items that appear under a resting pointer pick up focus too.
	if (interactive && usePointer && in.pointerValid && focus == 0 && hit.contains(in.px, in.py)) focus = id;

	float& a = anim[id];
	a = approach(a, (interactive && focus == id) ? 1.0f : 0.0f, 16.0f, dt);

	if (!interactive || activationUsed || focus != id || !(in.pressed & BTN_CONFIRM)) return false;
	if (usePointer && !(in.pointerValid && hit.contains(in.px, in.py))) return false;
	activationUsed = true;
	if (!silent) audio::play(audio::Sfx::Select);
	return true;
}

float Ui::hover(Id id) const {
	auto it = anim.find(id);
	return it == anim.end() ? 0.0f : easeOutCubic(it->second);
}

float Ui::ease(Id id, float target, float speed) {
	auto it = eased.find(id);
	if (it == eased.end()) it = eased.emplace(id, target).first;
	it->second = approach(it->second, target, speed, dt);
	return it->second;
}
