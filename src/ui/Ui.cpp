#include "ui/Ui.h"

#include <algorithm>
#include <cmath>

#include "audio/Audio.h"
#include "ui/Anim.h"

namespace {
constexpr float kDefaultRadius = 12.0f; // an item no widget gave a radius (Ui::noteRing)
}

Id makeId(std::string_view s, uint32_t salt) {
	uint32_t h = 2166136261u ^ (salt * 16777619u);
	for (char c : s) { h ^= (uint8_t)c; h *= 16777619u; }
	return h ? h : 1;
}

const Ui::Item* Ui::findPrev(Id id) const {
	for (auto& it : prevItems) if (it.id == id && it.layer == activeLayer) return &it;
	return nullptr;
}

const Ui::Item* Ui::itemUnderPointer() const {
	for (auto it = prevItems.rbegin(); it != prevItems.rend(); ++it)
		if (it->layer == activeLayer && it->hit.contains(in.px, in.py)) return &*it;
	return nullptr;
}

// The B press's state for this frame: takes BTN_BACK out of the input while the press is held on a drag area, and puts it back on the
// release frame of a press that never became a drag.
void Ui::updateBDrag() {
	const auto drawn = [this] {
		for (const Area& a : prevAreas)
			if (a.id == bArea_ && a.layer == activeLayer) return true;
		return false;
	};
	if (bArea_ && (!inputEnabled || !drawn())) endBDrag();
	if (!inputEnabled) return;

	if (!bArea_) {
		// Not while A holds the scroll bar, nor on the same frame as A: B is then what it is everywhere else.
		if (!(in.pressed & BTN_BACK) || (in.pressed & BTN_CONFIRM) || grabbed_ || !in.pointerValid) return;
		for (auto it = prevAreas.rbegin(); it != prevAreas.rend(); ++it)
			if (it->layer == activeLayer && it->r.contains(in.px, in.py)) {
				bArea_ = it->id;
				bDownX = in.px;
				bDownY = in.py;
				bOffset = 0;
				break;
			}
		if (!bArea_) return;
	} else if (!bDragging_ && (in.pressed & BTN_CONFIRM)) {
		endBDrag();
		return;
	}
	in.pressed &= ~(uint32_t)BTN_BACK;
	in.repeat &= ~(uint32_t)BTN_BACK;

	bPointerValid_ = in.pointerValid;
	if (in.pointerValid) {
		if (!bDragging_ && std::fabs(in.py - bDownY) > ui::kAutoScrollDeadZone) bDragging_ = true;
		bOffset = in.py - bDownY;
	}
	if (bDragging_) {
		usePointer = true;
		focus = 0;
	}
	if (in.held & BTN_BACK) return;
	// Released. The frame that ends a drag focuses what is under the pointer silently: a drag makes no sound.
	if (bDragging_) {
		const Item* under = in.pointerValid ? itemUnderPointer() : nullptr;
		focus = lastFocus = under ? under->id : 0;
	} else if (backOnPlainB) {
		in.pressed |= BTN_BACK;
	}
	endBDrag();
}

std::optional<float> Ui::dragArea(Id id, const Rect& r) {
	areas.push_back({id, r, layer});
	if (!bDragging_ || bArea_ != id || layer != activeLayer || !inputEnabled) return std::nullopt;
	return bPointerValid_ ? ui::autoScrollSpeed(bOffset) * dt : 0.0f;
}

const Ui::Link* Ui::findLink(Id from, uint32_t dir) const {
	for (const Link& l : prevLinks)
		if (l.from == from && (dir & l.dir) && !(l.repeatOnly && (in.pressed & dir))) return &l;
	return nullptr;
}

void Ui::beginFrame(const Input& input, float frameDt) {
	in = input;
	dt = frameDt;
	time += frameDt;
	navUnhandled = 0;
	activationUsed = false;
	topLayer = 0;

	prevItems.swap(items);
	items.clear();
	prevLinks.swap(links);
	links.clear();
	prevAreas.swap(areas);
	areas.clear();
	// A dialog opening or closing changes the live layer. Drop the (now stale) focus, so a resting pointer
	// re-focuses the item under it in item() this very frame. The D-pad default is cleared too: it belonged to
	// the other layer, and the layer that is now live sets its own while drawing this frame.
	if (modal != activeLayer) { activeLayer = modal; clearFocus(); }

	// Released: what is under the pointer takes the focus here, not later in item(), so that a release over the grabbed item keeps its focus
	// without a second hover tick (lastFocus would have seen nothing for a frame), and one over another item ticks like any pointer move.
	if (grabbed_ && !(in.held & BTN_CONFIRM)) {
		grabbed_ = 0;
		focus = 0;
		if (usePointer && in.pointerValid)
			if (const Item* under = itemUnderPointer()) focus = under->id;
	}
	if (grabbed_ && (!inputEnabled || !findPrev(grabbed_))) grabbed_ = 0;

	updateBDrag();
	if (!inputEnabled) return;

	// Pointer movement takes over focus (after a small dead zone, so IR jitter
	// does not steal focus from the D-pad).
	bool pointerTakesOver = !grabbed_ && !bDragging_ && in.pointerMoved &&
		(usePointer || std::hypot(in.px - anchorX, in.py - anchorY) > 8.0f);
	if (pointerTakesOver) {
		usePointer = true;
		focus = 0;
		if (const Item* under = itemUnderPointer()) focus = under->id;
	} else if (!grabbed_ && usePointer && !in.pointerValid && !(in.repeat & BTN_DIRS)) {
		focus = 0;
	}

	// D-pad spatial navigation.
	uint32_t dir = grabbed_ || bDragging_ ? 0 : in.repeat & BTN_DIRS;
	if (dir) {
		usePointer = false;
		anchorX = in.px;
		anchorY = in.py;
		const Item* cur = findPrev(focus);
		if (cur && !cur->nav) cur = nullptr; // the pointer rested on a pointer-only item: start at the default
		const Item* left = cur;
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
		// The ring travels from the widget left to the one reached; not when the D-pad only just appeared, and not from one out of view.
		if (animate && left && focus != left->id && left->hit.w > 0 && left->hit.h > 0) {
			ringTo = focus;
			ringFrom = left->ring;
			ringFromRadius = left->radius;
			ringFromClipped = left->clip.has_value();
			ringStart = time - dt; // it has moved one frame's worth when it is first drawn
		}
	}

	if (focus != lastFocus && focus != 0) audio::play(audio::Sfx::Hover);
	lastFocus = focus;
}

bool Ui::item(Id id, Rect r, Rect hit) {
	bool silent = silenceNext;
	silenceNext = false;
	items.push_back({id, r, hit, layer, !pointerOnly, kDefaultRadius, r, std::nullopt});
	pointerOnly = false;
	bool interactive = inputEnabled && layer == activeLayer;

	// Items that appear under a resting pointer pick up focus too.
	if (interactive && !bDragging_ && usePointer && in.pointerValid && focus == 0 && hit.contains(in.px, in.py)) focus = id;

	float& a = anim[id];
	a = approach(a, (interactive && focus == id) ? 1.0f : 0.0f, theme::anim::kHoverRate, dt);

	if (!interactive || activationUsed || focus != id || !(in.pressed & BTN_CONFIRM)) return false;
	if (usePointer && !(in.pointerValid && hit.contains(in.px, in.py))) return false;
	activationUsed = true;
	pressedId = id;
	pressedAt = time;
	if (!silent) audio::play(audio::Sfx::Select);
	return true;
}

float Ui::hover(Id id) const {
	auto it = anim.find(id);
	const float h = it == anim.end() ? 0.0f : easeOutCubic(it->second);
	return id == ringTo && id != 0 ? h * easeOutCubic(ringProgress()) : h;
}

float Ui::squash(Id id) const {
	return animate && id != 0 && id == pressedId ? anim::squash((float)(time - pressedAt)) : 0.0f;
}

void Ui::noteRing(Id id, const Rect& rect, float radius, std::optional<Rect> clip) {
	for (auto it = items.rbegin(); it != items.rend(); ++it)
		if (it->id == id && it->layer == layer) {
			it->ring = rect;
			it->radius = radius;
			it->clip = clip;
			return;
		}
}

float Ui::ringProgress() const { return ringTo ? anim::progress((float)(time - ringStart), theme::anim::kRingSec) : 1.0f; }

bool Ui::movingRing(Ring& out) const {
	const float p = ringProgress();
	// Gone when it has arrived, when the focus went elsewhere meanwhile (the pointer took over, a screen moved it), or when a dialog is
	// above the layer it travels on (one that opened this frame has not changed the live layer yet).
	if (p >= 1.0f || focus != ringTo || !inputEnabled || modal != activeLayer || topLayer > activeLayer) return false;
	for (const Item& it : items) {
		if (it.id != ringTo || it.layer != activeLayer) continue;
		const float e = easeOutCubic(p);
		out.r = {mixf(ringFrom.x, it.ring.x, e), mixf(ringFrom.y, it.ring.y, e), mixf(ringFrom.w, it.ring.w, e), mixf(ringFrom.h, it.ring.h, e)};
		const auto rad = [](float radius, const Rect& r) { return std::min({radius, r.w / 2, r.h / 2}); };
		out.radius = mixf(rad(ringFromRadius, ringFrom), rad(it.radius, it.ring), e);
		out.alpha = std::min(1.0f, (1.0f - p) / theme::anim::kRingFadePart);
		// Only between two widgets of a scrolled band: a ring coming from a button on a bar has to be able to leave it.
		out.clip = ringFromClipped ? it.clip : std::nullopt;
		return true;
	}
	return false;
}

float Ui::ease(Id id, float target, float speed) {
	auto it = eased.find(id);
	if (it == eased.end()) it = eased.emplace(id, target).first;
	it->second = approach(it->second, target, speed, dt);
	return it->second;
}
