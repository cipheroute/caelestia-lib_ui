// This file is part of Desktop App Toolkit,
// a set of libraries for developing nice desktop applications.
//
// For license and copyright information please follow this link:
// https://github.com/desktop-app/legal/blob/master/LEGAL
//
#include "ui/widgets/side_bar_button.h"

#include "ui/effects/animation_value.h"
#include "ui/effects/animations.h"
#include "ui/effects/ripple_animation.h"
#include "ui/painter.h"
#include "base/flat_map.h"
#include "base/flat_set.h"
#include "styles/style_widgets.h"
#include "styles/palette.h"

#include <QtCore/QElapsedTimer>
#include <QtCore/QPointer>
#include <QtGui/QPainterPath>
#include <QtGui/QtEvents>
#include <QAccessible>

#include <algorithm>
#include <cmath>

namespace Ui {
namespace {

constexpr auto kMaxLabelLines = 3;
constexpr auto kPremiumLockedOpacity = 0.6;
constexpr auto kExpressiveMorphDuration = crl::time(350);

struct SideBarPressState {
	Ui::Animations::Simple anim;
};

struct RailHoverGlide {
	float64 currentY = 0.;
	float64 velY = 0.;
	float64 targetY = 0.;
	float64 currentH = 0.;
	float64 targetH = 0.;
	float64 opacity = 0.;
	qint64 lastStepMs = 0;
	qint64 lastHoverSeenMs = -10000;
	bool hasTarget = false;
	bool crossedActive = false;
	QPointer<SideBarButton> hoveredButton;
	std::unique_ptr<Ui::Animations::Basic> ticker;
};

base::flat_map<const SideBarButton*, SideBarPressState*> sSideBarPressStates;
base::flat_map<const QWidget*, RailHoverGlide> sHoverGlides;
base::flat_set<const SideBarButton*> sActiveSideBarButtons;

[[nodiscard]] bool IsActiveButton(const SideBarButton *button) {
	return sActiveSideBarButtons.contains(button);
}

[[nodiscard]] qint64 RailHoverNowMs() {
	static QElapsedTimer sClock;
	if (!sClock.isValid()) {
		sClock.start();
	}
	return sClock.elapsed();
}

[[nodiscard]] bool IsRailParent(const QWidget *parent) {
	return parent
		&& (parent->property("caelestia_rail_list").toBool()
			|| parent->property("caelestia_rail_has_glide").toBool());
}

[[nodiscard]] bool IsRailReordering(const QWidget *parent) {
	return parent && parent->property("caelestia_rail_reordering").toBool();
}

void UpdateRailButtonsInSpan(
		QWidget *parent,
		float64 top,
		float64 bottom) {
	if (!parent) {
		return;
	}
	for (const auto child : parent->children()) {
		if (const auto btn = dynamic_cast<SideBarButton*>(child)) {
			if (btn->isHidden()) {
				continue;
			}
			const auto btnTop = float64(btn->y());
			const auto btnBottom = btnTop + float64(btn->height());
			if (btnBottom >= top && btnTop <= bottom) {
				btn->update();
			}
		}
	}
}

void ResetRailHoverGlide(RailHoverGlide &glide) {
	glide.opacity = 0.;
	glide.velY = 0.;
	glide.hasTarget = false;
	glide.crossedActive = false;
	glide.hoveredButton = nullptr;
	if (glide.ticker) {
		glide.ticker->stop();
	}
}

void StepAndScheduleRailHover(
		QWidget *parent,
		SideBarButton *hovered,
		bool entering) {
	if (!parent || !hovered) {
		return;
	}
	if (IsRailReordering(parent)) {
		if (const auto it = sHoverGlides.find(parent); it != sHoverGlides.end()) {
			const auto oldTop = it->second.currentY - 4.0;
			const auto oldBottom = it->second.currentY + it->second.currentH + 4.0;
			const auto hadVisible = it->second.hasTarget && it->second.opacity > 0.004;
			ResetRailHoverGlide(it->second);
			if (hadVisible) {
				UpdateRailButtonsInSpan(parent, oldTop, oldBottom);
			}
		}
		return;
	}
	const auto now = RailHoverNowMs();
	if (entering && IsActiveButton(hovered)) {
		QPointer<SideBarButton> prevHovered;
		if (const auto it = sHoverGlides.find(parent); it != sHoverGlides.end()) {
			auto &glide = it->second;
			prevHovered = glide.hoveredButton;
			glide.hoveredButton = nullptr;
			glide.lastHoverSeenMs = now - 100;
			glide.crossedActive = true;
			if (glide.hasTarget && glide.ticker && !glide.ticker->animating()) {
				glide.lastStepMs = now;
				glide.ticker->start();
			}
		}
		if (prevHovered
			&& prevHovered != hovered
			&& prevHovered->isOver()
			&& !prevHovered->isDown()) {
			prevHovered->setSynteticOver(false);
		}
		return;
	}
	QPointer<SideBarButton> prevHovered;
	{
		auto &glide = sHoverGlides[parent];
		if (glide.lastStepMs == 0) {
			glide.lastStepMs = now;
		}
		if (entering) {
			const auto targetY = float64(hovered->y());
			const auto targetH = float64(hovered->height());
			auto activeBetween = false;
			if (glide.hasTarget) {
				const auto spanTop = std::min(glide.currentY, targetY) + 1.;
				const auto spanBottom = std::max(
					glide.currentY + glide.currentH,
					targetY + targetH) - 1.;
				for (const auto child : parent->children()) {
					const auto btn = dynamic_cast<const SideBarButton*>(child);
					if (btn
						&& btn != hovered
						&& !btn->isHidden()
						&& IsActiveButton(btn)
						&& btn->y() + btn->height() > spanTop
						&& btn->y() < spanBottom) {
						activeBetween = true;
						break;
					}
				}
			}
			if (!glide.hasTarget
				|| glide.opacity < 0.02
				|| glide.crossedActive
				|| activeBetween) {
				const auto hadVisibleOld = glide.hasTarget && glide.opacity > 0.004;
				const auto oldTop = glide.currentY - 4.0;
				const auto oldBottom = glide.currentY + glide.currentH + 4.0;
				glide.currentY = targetY;
				glide.currentH = targetH;
				glide.velY = 0.;
				glide.opacity = 0.;
				if (hadVisibleOld) {
					UpdateRailButtonsInSpan(parent, oldTop, oldBottom);
				}
			}
			prevHovered = glide.hoveredButton;
			glide.crossedActive = false;
			glide.targetY = targetY;
			glide.targetH = targetH;
			glide.lastHoverSeenMs = now;
			glide.hasTarget = true;
			glide.hoveredButton = hovered;
		} else if (glide.hoveredButton == hovered) {
			glide.hoveredButton = nullptr;
			const auto isRail = IsRailParent(parent);
			glide.lastHoverSeenMs = isRail ? now : (now - 50);
		}
		if (!glide.ticker) {
			const auto weakParent = QPointer<QWidget>(parent);
			glide.ticker = std::make_unique<Ui::Animations::Basic>([weakParent, parent](crl::time) {
				const auto git = sHoverGlides.find(parent);
				if (!weakParent || git == sHoverGlides.end()) {
					return false;
				}
				auto &g = git->second;
				if (IsRailReordering(weakParent)) {
					g.opacity = 0.;
					g.velY = 0.;
					g.hasTarget = false;
					g.crossedActive = false;
					g.hoveredButton = nullptr;
					for (const auto child : weakParent->children()) {
						if (const auto btn = dynamic_cast<SideBarButton*>(child)) {
							if (!btn->isHidden()) {
								btn->update();
							}
						}
					}
					return false;
				}
				const auto tNow = RailHoverNowMs();
				if (g.hoveredButton
					&& (g.hoveredButton->isHidden() || !g.hoveredButton->isOver())) {
					g.hoveredButton = nullptr;
					const auto isRail = IsRailParent(weakParent);
					if (!isRail) {
						g.lastHoverSeenMs = tNow - 50;
					}
				}
				if (g.hoveredButton && !g.hoveredButton->isHidden()) {
					g.targetY = float64(g.hoveredButton->y());
					g.targetH = float64(g.hoveredButton->height());
					g.lastHoverSeenMs = tNow;
				}
				const auto prevY = g.currentY;
				const auto prevH = g.currentH;
				const auto dt = std::clamp(float64(tNow - g.lastStepMs) / 1000.0, 0., 0.05);
				g.lastStepMs = tNow;
				if (g.hasTarget && dt > 0.) {
					const auto steps = std::max(1, int(std::ceil(dt / 0.004)));
					const auto h = dt / steps;
					for (auto i = 0; i < steps; ++i) {
						const auto accel = 320.0 * (g.targetY - g.currentY) - 30.0 * g.velY;
						g.velY += accel * h;
						g.currentY += g.velY * h;
					}
					if (std::abs(g.targetY - g.currentY) < 0.15 && std::abs(g.velY) < 0.5) {
						g.currentY = g.targetY;
						g.velY = 0.;
					}
					g.currentH += (g.targetH - g.currentH) * (1.0 - std::exp(-dt * 22.0));
					const auto maxY = std::max(
						0.,
						float64(weakParent->height()) - g.currentH);
					if (g.currentY < 0.) {
						g.currentY = 0.;
						if (g.velY < 0.) {
							g.velY = 0.;
						}
					} else if (g.currentY > maxY) {
						g.currentY = maxY;
						if (g.velY > 0.) {
							g.velY = 0.;
						}
					}
					for (const auto child : weakParent->children()) {
						const auto btn = dynamic_cast<const SideBarButton*>(child);
						if (!btn || btn->isHidden() || !IsActiveButton(btn)) {
							continue;
						}
						if (g.targetY + g.targetH <= btn->y() + 1.
							&& g.currentY + g.currentH > btn->y()) {
							g.currentY = btn->y() - g.currentH;
							if (g.velY > 0.) {
								g.velY = 0.;
							}
						} else if (g.targetY >= btn->y() + btn->height() - 1.
							&& g.currentY < btn->y() + btn->height()) {
							g.currentY = btn->y() + btn->height();
							if (g.velY < 0.) {
								g.velY = 0.;
							}
						}
					}
				}
				const auto activeHover = (g.hoveredButton != nullptr)
					|| ((tNow - g.lastHoverSeenMs) <= 45);
				const auto goalOp = activeHover ? 1.0 : 0.0;
				const auto opRate = (goalOp > g.opacity) ? 24.0 : 9.0;
				g.opacity += (goalOp - g.opacity) * (1.0 - std::exp(-dt * opRate));
				const auto justFinished = (goalOp == 0.0 && g.opacity < 0.004);
				if (justFinished) {
					g.opacity = 0.0;
					g.hasTarget = false;
					g.crossedActive = false;
				}
				const auto dirtyTop = std::min(prevY, g.currentY) - 4.0;
				const auto dirtyBottom = std::max(prevY + prevH, g.currentY + g.currentH) + 4.0;
				for (const auto child : weakParent->children()) {
					if (const auto btn = dynamic_cast<SideBarButton*>(child)) {
						if (btn->isHidden()) {
							continue;
						}
						const auto btnTop = float64(btn->y());
						const auto btnBottom = btnTop + float64(btn->height());
						if (justFinished
							|| btn == g.hoveredButton
							|| (btnBottom >= dirtyTop && btnTop <= dirtyBottom)) {
							btn->update();
						}
					}
				}
				const auto fadingOut = (g.hoveredButton == nullptr) && g.hasTarget;
				const auto moving = fadingOut
					|| (g.hasTarget
						&& ((std::abs(g.targetY - g.currentY) >= 0.15)
							|| (std::abs(g.velY) >= 0.5)
							|| (std::abs(goalOp - g.opacity) >= 0.004)));
				return moving;
			});
			QObject::connect(parent, &QObject::destroyed, parent, [parent] {
				sHoverGlides.erase(parent);
			});
		}
		if (!glide.ticker->animating()) {
			glide.lastStepMs = now;
			glide.ticker->start();
		}
	}
	if (prevHovered
		&& prevHovered != hovered
		&& prevHovered->isOver()
		&& !prevHovered->isDown()) {
		prevHovered->setSynteticOver(false);
	}
}

[[nodiscard]] uint32 SideBarColorKey(const QColor &c) {
	return (uint32(c.red()) << 24)
		| (uint32(c.green()) << 16)
		| (uint32(c.blue()) << 8)
		| uint32(c.alpha());
}

[[nodiscard]] QColor ResolveBadgeForeground(
		const QColor &fgCol,
		const QColor &bgCol) {
	static base::flat_map<std::pair<uint32, uint32>, QColor> sCache;
	const auto key = std::make_pair(
		SideBarColorKey(fgCol),
		SideBarColorKey(bgCol));
	if (const auto it = sCache.find(key); it != sCache.end()) {
		return it->second;
	}
	const auto srgbLuma = [](const QColor &c) {
		const auto lin = [](float64 v) {
			const auto u = std::clamp(v, 0.0, 1.0);
			return (u <= 0.03928) ? (u / 12.92) : std::pow((u + 0.055) / 1.055, 2.4);
		};
		return 0.2126 * lin(c.redF())
			+ 0.7152 * lin(c.greenF())
			+ 0.0722 * lin(c.blueF());
	};
	const auto wcagRatio = [&](const QColor &a, const QColor &b) {
		const auto la = srgbLuma(a);
		const auto lb = srgbLuma(b);
		return (std::max(la, lb) + 0.05) / (std::min(la, lb) + 0.05);
	};
	const auto lightFallback = QColor(245, 243, 248);
	const auto darkFallback = QColor(20, 18, 24);
	const auto chosenFg = (wcagRatio(fgCol, bgCol) >= 4.5)
		? fgCol
		: (wcagRatio(lightFallback, bgCol) >= wcagRatio(darkFallback, bgCol)
			? lightFallback
			: darkFallback);
	if (sCache.size() > 64) {
		sCache.clear();
	}
	sCache.emplace(key, chosenFg);
	return chosenFg;
}

[[nodiscard]] SideBarPressState *FindPressState(const SideBarButton *button) {
	const auto i = sSideBarPressStates.find(button);
	return (i != end(sSideBarPressStates)) ? i->second : nullptr;
}

[[nodiscard]] bool ReportsSelection(
		not_null<const AbstractButton*> button) {
	return button->isPageTab()
		|| (button->isListItem() && button->isVisibleTo(button->window()));
}

} // namespace

SideBarButton::SideBarButton(
	not_null<QWidget*> parent,
	const TextWithEntities &title,
	const style::SideBarButton &st,
	Text::MarkedContext context,
	Fn<bool()> paused)
: RippleButton(parent, st.ripple)
, _st(st)
, _text(kQFixedMax)
, _paused(paused)
, _context(std::move(context)) {
	_context.repaint = [this] { update(); };
	_text.setMarkedText(
		_st.style,
		title,
		kMarkupTextOptions,
		_context);
	setAttribute(Qt::WA_OpaquePaintEvent);

	const auto pressState = lifetime().make_state<SideBarPressState>();
	sSideBarPressStates.emplace(this, pressState);
	lifetime().add([this] {
		sSideBarPressStates.erase(this);
		sActiveSideBarButtons.erase(this);
		const auto now = RailHoverNowMs();
		for (auto &[parent, glide] : sHoverGlides) {
			if (glide.hoveredButton == this) {
				glide.hoveredButton = nullptr;
				glide.lastHoverSeenMs = now - 100;
				if (glide.hasTarget && glide.ticker && !glide.ticker->animating()) {
					glide.lastStepMs = now;
					glide.ticker->start();
				}
			}
		}
	});

	style::PaletteChanged(
	) | rpl::on_next([this] {
		_iconCache = _iconCacheActive = QImage();
		_lock.iconCache = _lock.iconCacheActive = QImage();
		update();
	}, lifetime());
}

void SideBarButton::setActive(bool active) {
	if (_active == active) {
		return;
	}
	_active = active;
	if (active) {
		sActiveSideBarButtons.insert(this);
		if (const auto p = parentWidget()) {
			if (const auto it = sHoverGlides.find(p);
				it != sHoverGlides.end() && it->second.hoveredButton == this) {
				ResetRailHoverGlide(it->second);
				for (const auto child : p->children()) {
					if (const auto btn = dynamic_cast<SideBarButton*>(child)) {
						if (!btn->isHidden()) {
							btn->update();
						}
					}
				}
			}
		}
	} else {
		sActiveSideBarButtons.erase(this);
	}
	if (anim::ExpressiveEnabled()) {
		_a_morphActive.start(
			[this] { update(); },
			active ? 0. : 1.,
			active ? 1. : 0.,
			kExpressiveMorphDuration,
			anim::transition(anim::expressiveSpatial));
	} else {
		_a_morphActive.stop();
	}
	if (ReportsSelection(this)) {
		// Announce selection via a dedicated selection event (the Windows
		// bridge maps these to UIA_SelectionItem_ElementSelected); a generic
		// state-change event is ignored for the selected state.
		auto event = QAccessibleEvent(
			this,
			active ? QAccessible::SelectionAdd : QAccessible::SelectionRemove);
		QAccessible::updateAccessibility(&event);
	}
	update();
}

AccessibilityState SideBarButton::accessibilityState() const {
	// Merge the base state so plain buttons keep reporting `pressed`. A tab or
	// shown list item exposes the active one as selected - persistently,
	// independent of keyboard focus. A locked (premium) folder stays a
	// focusable, invokable item but can never become current, so it isn't
	// selectable.
	auto state = RippleButton::accessibilityState();
	if (ReportsSelection(this)) {
		state.selectable = !_lock.locked;
		state.selected = _active;
	}
	return state;
}

void SideBarButton::setBadge(const QString &badge, bool muted) {
	if (_badge.toString() == badge && _badgeMuted == muted) {
		return;
	}
	_badge.setText(_st.badgeStyle, badge);
	_badgeMuted = muted;
	const auto width = badge.isEmpty()
		? 0
		: std::max(_st.badgeHeight, _badge.maxWidth() + 2 * _st.badgeSkip);
	if (_iconCacheBadgeWidth != width) {
		_iconCacheBadgeWidth = width;
		_iconCache = _iconCacheActive = QImage();
	}
	accessibilityNameChanged();
	update();
}

void SideBarButton::setIconOverride(
		const style::icon *iconOverride,
		const style::icon *iconOverrideActive) {
	_iconOverride = iconOverride;
	_iconOverrideActive = iconOverrideActive;
	_iconCache = _iconCacheActive = QImage();
	update();
}

void SideBarButton::setIconPainter(
		Fn<bool(QPainter &, QRect, QColor)> painter) {
	_iconPainter = std::move(painter);
	_iconCache = _iconCacheActive = QImage();
	update();
}

void SideBarButton::setLocked(bool locked) {
	if (_lock.locked == locked) {
		return;
	}
	_lock.locked = locked;
	_iconCache = _iconCacheActive = QImage();
	const auto charFiller = QChar('l');
	auto result = TextWithEntities();
	auto skipCount = 0;
	if (_lock.locked) {
		const auto targetWidth = st::sideBarButtonLockSize.width();
		auto count = 1;
		auto fillerWidth = 0;
		while (count < 16) {
			const auto candidate = QString().fill(charFiller, count);
			fillerWidth = Text::String(_st.style, candidate).maxWidth();
			if (fillerWidth >= targetWidth) {
				break;
			}
			++count;
		}
		_lock.fillerCount = count;
		_lock.fillerWidth = fillerWidth;
		result.append(QString().fill(charFiller, count));
	} else {
		skipCount = _lock.fillerCount;
		_lock.fillerCount = 0;
		_lock.fillerWidth = 0;
	}
	const auto len = _text.length();
	result.append(_text.toTextWithEntities({
		ushort(std::min(skipCount, len)),
		ushort(len),
	}));
	_text.setMarkedText(_st.style, result, kMarkupTextOptions, _context);
	_textLayoutWidth = -1;
	update();
}

bool SideBarButton::locked() const {
	return _lock.locked;
}

void SideBarButton::setShowIcon(bool shown) {
	if (_showIcon == shown) {
		return;
	}
	_showIcon = shown;
	update();
}

void SideBarButton::setShowText(bool shown) {
	if (_showText == shown) {
		return;
	}
	_showText = shown;
	_iconCache = _iconCacheActive = QImage();
	if (const auto current = width()) {
		resizeToWidth(current);
	}
	update();
}

int SideBarButton::resizeGetHeight(int newWidth) {
	auto result = _st.minHeight;
	if (!_showText) {
		return result;
	}
	const auto pillInsetX = style::ConvertScale(4);
	const auto textSkip = std::max(
		_st.textSkip,
		pillInsetX + style::ConvertScale(4));
	const auto available = std::max(newWidth - textSkip * 2, 1);
	const auto text = std::min(
		_text.countDimensions(
			Text::SimpleGeometry(available, kMaxLabelLines, 0, false)).height,
		_st.style.font->height * kMaxLabelLines);
	const auto add = text - _st.style.font->height;
	return result + std::max(add, 0);
}

void SideBarButton::onStateChanged(State was, StateChangeSource source) {
	RippleButton::onStateChanged(was, source);

	if (!anim::ExpressiveEnabled()) {
		_a_morphHover.stop();
		if (const auto pressState = FindPressState(this)) {
			pressState->anim.stop();
		}
		return;
	}
	const auto wasEnabled = !(was & StateFlag::Disabled);
	const auto nowEnabled = !isDisabled();
	const auto over = isOver() && nowEnabled;
	const auto wasOver = static_cast<bool>(was & StateFlag::Over) && wasEnabled;
	if (over != wasOver) {
		StepAndScheduleRailHover(parentWidget(), this, over);
		_a_morphHover.start(
			[this] { update(); },
			over ? 0. : 1.,
			over ? 1. : 0.,
			over ? 160 : 320,
			anim::transition(over
				? anim::expressiveEffects
				: anim::emphasizedDecelerate));
	}
	const auto down = isDown() && nowEnabled;
	const auto wasDown = static_cast<bool>(was & StateFlag::Down) && wasEnabled;
	if (down != wasDown) {
		if (const auto pressState = FindPressState(this)) {
			pressState->anim.start(
				[this] { update(); },
				down ? 0. : 1.,
				down ? 1. : 0.,
				down ? 160 : 240,
				anim::transition(down
					? anim::expressiveEffects
					: anim::expressiveSpatial));
		}
	}
}

void SideBarButton::paintEvent(QPaintEvent *e) {
	auto p = QPainter(this);
	const auto clip = e->rect();

	const auto parent = parentWidget();
	const auto isRail = IsRailParent(parent);
	const auto isReordering = IsRailReordering(parent);
	const auto isDragged = property("caelestia_rail_dragged").toBool();

	const auto expressive = anim::ExpressiveEnabled();
	const auto pillInsetX = style::ConvertScale(4);
	const auto pillInsetY = style::ConvertScale(3);
	const auto textSkip = std::max(
		_st.textSkip,
		pillInsetX + style::ConvertScale(4));
	const auto pillRect = rect().marginsRemoved(QMargins(
		pillInsetX,
		pillInsetY,
		pillInsetX,
		pillInsetY));
	const auto hovered = isOver() && !isDisabled();
	const auto rawHover = expressive
		? _a_morphHover.value(hovered ? 1. : 0.)
		: 0.;
	const auto rawActive = expressive
		? _a_morphActive.value(_active ? 1. : 0.)
		: 0.;
	const auto pressState = FindPressState(this);
	const auto rawPress = (expressive && pressState)
		? pressState->anim.value(isDown() ? 1. : 0.)
		: (isDown() ? 1. : 0.);
	const auto hoverVal = std::clamp(rawHover, 0., 1.);
	const auto activeVal = std::clamp(rawActive, 0., 1.);
	const auto pressVal = std::clamp(rawPress, 0., 1.);
	const auto maxRadius = std::max(0., std::min(pillRect.width(), pillRect.height()) / 2.);
	const auto idleR = std::min(
		float64(style::ConvertScale(12)),
		maxRadius);
	const auto hoverR = std::min(
		float64(style::ConvertScale(14)),
		maxRadius);
	const auto activeR = std::min(
		float64(style::ConvertScale(14)),
		maxRadius);
	const auto pressR = std::min(
		float64(style::ConvertScale(10)),
		maxRadius);
	const auto hoverMorphR = idleR
		+ (hoverR - idleR) * std::clamp(rawHover, -0.15, 1.15);
	const auto activeMorphR = hoverMorphR
		+ (activeR - hoverMorphR) * std::clamp(rawActive, -0.15, 1.15);
	const auto radius = [&]() -> float64 {
		if (!expressive) {
			return std::min(float64(style::ConvertScale(14)), maxRadius);
		}
		if (isDragged) {
			return activeR;
		}
		if (isRail && _active) {
			return std::clamp(
				activeR + (pressR - activeR) * pressVal,
				0.,
				maxRadius);
		}
		return std::clamp(
			activeMorphR + (pressR - activeMorphR) * pressVal,
			0.,
			maxRadius);
	}();

	if (!isDragged) {
		p.fillRect(clip, _st.textBg);
	} else if (!pillRect.isEmpty()) {
		auto hq = PainterHighQualityEnabler(p);
		p.setPen(Qt::NoPen);
		p.setBrush(_st.textBg);
		p.drawRoundedRect(pillRect, radius, radius);
	}

	const auto hasGlidingPill = expressive
		&& !anim::Disabled()
		&& !isReordering
		&& parent
		&& parent->property("caelestia_rail_has_glide").toBool();
	const auto classicHoverColor = [&] {
		auto color = _st.textBgActive->c;
		color.setAlphaF(color.alphaF() * 0.45);
		return color;
	}();
	const auto hoverPlaqueColor = anim::with_alpha(
		st::windowBgOver->c,
		0.55 * hoverVal);
	const auto plaqueColor = [&]() -> QColor {
		if (!expressive || anim::Disabled()) {
			return _active ? _st.textBgActive->c : classicHoverColor;
		}
		if (isRail) {
			return _active ? _st.textBgActive->c : hoverPlaqueColor;
		}
		if (_active || activeVal > 0.01) {
			return anim::with_alpha(_st.textBgActive->c, activeVal);
		}
		return hoverPlaqueColor;
	}();
	const auto scale = (expressive && !isDragged)
		? (1.0 - 0.045 * rawPress)
		: 1.0;
	const auto applyScale = (std::abs(scale - 1.0) > 0.002);
	const auto applyContentTransform = [&] {
		if (applyScale) {
			const auto cx = width() / 2.;
			const auto cy = height() / 2.;
			p.save();
			p.setRenderHint(QPainter::Antialiasing, true);
			p.setRenderHint(QPainter::SmoothPixmapTransform, true);
			p.translate(cx, cy);
			p.scale(scale, scale);
			p.translate(-cx, -cy);
		}
	};
	const auto paintDragPlaque = [&] {
		if (!isDragged || pillRect.isEmpty()) {
			return;
		}
		const auto visualActive = _active ? 1.0 : 0.0;
		auto hq = PainterHighQualityEnabler(p);
		const auto inactiveFill = anim::color(
			st::windowBgOver->c,
			_st.textBgActive->c,
			0.12);
		auto fill = anim::color(inactiveFill, _st.textFgActive->c, visualActive);
		const auto fillAlpha = 0.85 * (1.0 - visualActive) + 0.10 * visualActive;
		fill.setAlphaF(std::clamp(fillAlpha, 0., 1.));
		p.setPen(Qt::NoPen);
		p.setBrush(fill);
		p.drawRoundedRect(QRectF(pillRect), radius, radius);

		auto rim = anim::color(_st.textBgActive->c, _st.textFgActive->c, visualActive);
		rim.setAlphaF(0.28);
		p.setBrush(Qt::NoBrush);
		p.setPen(QPen(rim, 1.));
		p.drawRoundedRect(
			QRectF(pillRect).adjusted(0.5, 0.5, -0.5, -0.5),
			std::max(0., radius - 0.5),
			std::max(0., radius - 0.5));
	};
	const auto paintGlidingHover = [&] {
		if (!expressive || anim::Disabled() || !parent) {
			return;
		}
		if (isReordering) {
			if (const auto git = sHoverGlides.find(parent);
				git != sHoverGlides.end() && git->second.hasTarget) {
				ResetRailHoverGlide(git->second);
			}
			return;
		}
		if (_active) {
			if (!isDragged && hoverVal > 0.005 && !pillRect.isEmpty()) {
				auto hq = PainterHighQualityEnabler(p);
				p.setPen(Qt::NoPen);
				p.setBrush(anim::with_alpha(_st.textFgActive->c, 0.08 * hoverVal));
				p.drawRoundedRect(QRectF(pillRect), radius, radius);
			}
			return;
		}
		if (hovered) {
			auto git = sHoverGlides.find(parent);
			if (git == sHoverGlides.end() || !git->second.hasTarget) {
				StepAndScheduleRailHover(parent, this, true);
				git = sHoverGlides.find(parent);
				if (git != sHoverGlides.end()) {
					git->second.currentY = float64(y());
					git->second.targetY = float64(y());
					git->second.currentH = float64(height());
					git->second.targetH = float64(height());
					git->second.velY = 0.;
					git->second.opacity = 1.;
				}
			}
		}
		const auto git = sHoverGlides.find(parent);
		if (git == sHoverGlides.end()
			|| !git->second.hasTarget
			|| git->second.opacity <= 0.005) {
			return;
		}
		auto &glide = git->second;
		if (glide.hoveredButton
			&& (!glide.ticker || !glide.ticker->animating())
			&& (std::abs(glide.currentY - glide.hoveredButton->y()) > 0.5
				|| std::abs(glide.currentH - glide.hoveredButton->height()) > 0.5)) {
			glide.currentY = glide.targetY = float64(glide.hoveredButton->y());
			glide.currentH = glide.targetH = float64(glide.hoveredButton->height());
			glide.velY = 0.;
		}
		const auto localHover = QRectF(
			pillInsetX,
			(glide.currentY - y()) + pillInsetY,
			std::max(1, width() - 2 * pillInsetX),
			std::max(1., glide.currentH - 2 * pillInsetY));
		if (!localHover.intersects(QRectF(rect()))) {
			return;
		}
		const auto maxHoverR = std::max(
			0.,
			std::min(localHover.width(), localHover.height()) / 2.);
		const auto alignedOnThis = (glide.hoveredButton == this)
			&& (std::abs(glide.currentY - y()) < 0.5)
			&& (std::abs(glide.currentH - height()) < 0.5);
		const auto glideHoverR = std::min(
			alignedOnThis ? radius : float64(style::ConvertScale(14)),
			maxHoverR);
		const auto glideAlpha = glide.opacity;
		if (glideAlpha <= 0.005) {
			return;
		}
		auto hq = PainterHighQualityEnabler(p);
		const auto inactiveFill = anim::color(
			st::windowBgOver->c,
			_st.textBgActive->c,
			0.12);
		auto fill = inactiveFill;
		fill.setAlphaF(std::clamp(0.85 * glide.opacity, 0., 1.));
		p.setPen(Qt::NoPen);
		p.setBrush(fill);
		p.drawRoundedRect(localHover, glideHoverR, glideHoverR);

		auto rim = _st.textBgActive->c;
		rim.setAlphaF(std::clamp(0.22 * glide.opacity, 0., 1.));
		p.setBrush(Qt::NoBrush);
		p.setPen(QPen(rim, 1.));
		p.drawRoundedRect(
			localHover.adjusted(0.5, 0.5, -0.5, -0.5),
			std::max(0., glideHoverR - 0.5),
			std::max(0., glideHoverR - 0.5));
	};
	if (hasGlidingPill) {
		const auto localPill = parent->property("caelestia_rail_pill_rect")
			.toRectF()
			.translated(-x(), -y());
		if (!localPill.isEmpty() && localPill.intersects(QRectF(rect()))) {
			const auto maxGlideR = std::max(
				0.,
				std::min(localPill.width(), localPill.height()) / 2.);
			const auto glideR = _active
				? std::clamp(activeR + (pressR - activeR) * pressVal, 0., maxGlideR)
				: std::min(float64(style::ConvertScale(14)), maxGlideR);
			auto hq = PainterHighQualityEnabler(p);
			p.setPen(Qt::NoPen);
			p.setBrush(_st.textBgActive->c);
			p.drawRoundedRect(localPill, glideR, glideR);
		}
		paintGlidingHover();
	} else {
		const auto paintStaticPlaque = _active
			|| ((!expressive || anim::Disabled()) && hovered)
			|| (!isRail && expressive && !anim::Disabled() && activeVal > 0.01);
		if (paintStaticPlaque && !pillRect.isEmpty()) {
			auto hq = PainterHighQualityEnabler(p);
			p.setPen(Qt::NoPen);
			p.setBrush(plaqueColor);
			p.drawRoundedRect(pillRect, radius, radius);
		}
		if (isDragged) {
			paintDragPlaque();
		} else {
			paintGlidingHover();
		}
	}

	if (hasRipple() && !isDragged && !pillRect.isEmpty()) {
		p.save();
		auto hq = PainterHighQualityEnabler(p);
		auto clipPath = QPainterPath();
		clipPath.addRoundedRect(pillRect, radius, radius);
		p.setClipPath(
			clipPath,
			p.hasClipping() ? Qt::IntersectClip : Qt::ReplaceClip);
		const auto rippleColor = (_active || activeVal > 0.5)
			? anim::with_alpha(_st.textFgActive->c, 0.14)
			: anim::with_alpha(st::windowFg->c, 0.12);
		RippleButton::paintRipple(p, 0, 0, &rippleColor);
		p.restore();
	}

	applyContentTransform();

	if (_lock.locked) {
		p.setOpacity(kPremiumLockedOpacity);
	}

	if (_showIcon) {
		const auto x = iconLeft();
		const auto y = iconTop();
		PainterHighQualityEnabler hq(p);
		if (_iconCacheBadgeWidth || (_lock.locked && !_showText)) {
			validateIconCache();
			p.drawImage(x, y, _active ? _iconCacheActive : _iconCache);
		} else {
			paintIcon(p, QPoint(x, y), width());
		}
	}
	const auto availableWidth = std::max(width() - 2 * textSkip, 1);
	if (_showText && !_text.isEmpty() && _textLayoutWidth != availableWidth) {
		const auto textDimensions = _text.countDimensions(
			Text::SimpleGeometry(availableWidth, kMaxLabelLines, 0, false),
			{ .lineWidths = true, .reserve = kMaxLabelLines });
		_textLayoutWidth = availableWidth;
		_textLayoutLines = std::clamp(
			int(textDimensions.lineWidths.size()),
			1,
			kMaxLabelLines);
		_textLayoutFirstLineWidth = textDimensions.lineWidths.empty()
			? 0
			: textDimensions.lineWidths.front();
		_textLayoutMaxLineWidth = textDimensions.width;
	}
	if (_showText && !_text.isEmpty()) {
		const auto lines = _textLayoutLines;
		const auto fitScale = (_textLayoutMaxLineWidth > availableWidth && availableWidth > 0)
			? std::clamp(
				float64(availableWidth) / float64(_textLayoutMaxLineWidth),
				0.78,
				1.0)
			: 1.0;
		const auto applyTextScale = (fitScale < 0.999);
		const auto scaledAvailable = applyTextScale
			? std::max(1, int(std::floor(float64(availableWidth) / fitScale)))
			: availableWidth;
		const auto forceBreak = applyTextScale && (_textLayoutMaxLineWidth > scaledAvailable);
		const auto drawAvail = forceBreak ? scaledAvailable : availableWidth;
		const auto drawLeft = forceBreak
			? int(std::round(width() / 2.0 - drawAvail / 2.0))
			: textSkip;
		p.save();
		if (!pillRect.isEmpty()) {
			const auto clipPad = style::ConvertScale(2);
			const auto textClipRect = QRect(
				pillRect.left() + clipPad,
				0,
				std::max(1, pillRect.width() - 2 * clipPad),
				height());
			p.setClipRect(
				textClipRect,
				p.hasClipping() ? Qt::IntersectClip : Qt::ReplaceClip);
		}
		if (applyTextScale) {
			p.setRenderHint(QPainter::Antialiasing, true);
			p.setRenderHint(QPainter::SmoothPixmapTransform, true);
			const auto cx = width() / 2.0;
			const auto cy = _st.textTop + (lines * _st.style.font->height) / 2.0;
			p.translate(cx, cy);
			p.scale(fitScale, fitScale);
			p.translate(-cx, -cy);
		}
		auto lockMaskRect = QRectF();
		if (_lock.locked && _textLayoutFirstLineWidth > 0) {
			const auto firstLineWidth = std::min(
				_textLayoutFirstLineWidth,
				drawAvail);
			const auto fillerWidth = std::min(
				float64(_lock.fillerWidth),
				float64(firstLineWidth));
			const auto lockLeft = float64(
				drawLeft + std::max(0, drawAvail - firstLineWidth) / 2);
			const auto maskTop = float64(_st.textTop - 1);
			const auto maskBottom = float64(_st.textTop + _st.style.font->height);
			lockMaskRect = QRectF(
				lockLeft - 1.,
				maskTop,
				fillerWidth + 1.,
				std::max(0., maskBottom - maskTop));
		}
		const auto clipLockFiller = !lockMaskRect.isEmpty();
		if (clipLockFiller) {
			p.save();
			auto textClip = QPainterPath();
			textClip.setFillRule(Qt::OddEvenFill);
			textClip.addRect(QRectF(
				drawLeft - width(),
				-height(),
				width() * 3.,
				height() * 3.));
			textClip.addRect(lockMaskRect);
			p.setClipPath(
				textClip,
				p.hasClipping() ? Qt::IntersectClip : Qt::ReplaceClip);
		}
		p.setPen(_active
			? _st.textFgActive->c
			: (expressive && hoverVal > 0.01)
			? anim::color(_st.textFg->c, st::windowFg->c, hoverVal)
			: _st.textFg->c);
		_text.draw(p, {
			.position = { drawLeft, _st.textTop },
			.availableWidth = drawAvail,
			.align = style::al_top,
			.pausedEmoji = _paused && _paused(),
			.elisionLines = lines,
			.elisionBreakEverywhere = forceBreak,
		});
		if (clipLockFiller) {
			p.restore();
		}
		if (_lock.locked && _textLayoutFirstLineWidth > 0) {
			validateLockIconCache();

			const auto &icon = _active ? _lock.iconCacheActive : _lock.iconCache;
			const auto size = icon.size() / style::DevicePixelRatio();
			const auto firstLineWidth = std::min(
				_textLayoutFirstLineWidth,
				drawAvail);
			const auto lockLeft = float64(
				drawLeft + std::max(0, drawAvail - firstLineWidth) / 2);
			p.save();
			p.translate(
				lockLeft + std::max(0., (_lock.fillerWidth - size.width()) / 2.),
				_st.textTop + (_st.style.font->height - size.height()) / 2.);
			p.drawImage(0, 0, icon);
			p.restore();
		}
		p.restore();
	}

	if (_iconCacheBadgeWidth) {
		const auto desiredLeft = width() / 2 + _st.badgePosition.x();
		const auto maxRight = pillRect.isEmpty()
			? (width() - style::ConvertScale(4))
			: (pillRect.right() - style::ConvertScale(2));
		const auto x = std::min(
			desiredLeft,
			maxRight - _iconCacheBadgeWidth);
		const auto y = _st.badgePosition.y();

		auto hq = PainterHighQualityEnabler(p);
		p.setPen(Qt::NoPen);
		const auto &badgeBrush = _active
			? (_badgeMuted ? _st.badgeBgMutedActive : _st.badgeBgActive)
			: (_badgeMuted ? _st.badgeBgMuted : _st.badgeBg);
		p.setBrush(badgeBrush);
		const auto r = _st.badgeHeight / 2;
		p.drawRoundedRect(x, y, _iconCacheBadgeWidth, _st.badgeHeight, r, r);

		p.setPen(ResolveBadgeForeground(_st.badgeFg->c, badgeBrush->c));
		_badge.draw(
			p,
			x + (_iconCacheBadgeWidth - _badge.maxWidth()) / 2,
			y + (_st.badgeHeight - _st.badgeStyle.font->height) / 2,
			width());
	}
	if (_lock.locked && !_showText) {
		validateLockIconCache();

		const auto &icon = _active ? _lock.iconCacheActive : _lock.iconCache;
		const auto size = icon.size() / style::DevicePixelRatio();
		const auto &folder = computeIcon();
		const auto shift = st::sideBarButtonLockCornerShift;
		p.save();
		p.translate(
			iconLeft() + folder.width() - shift - size.width() / 2,
			iconTop() + folder.height() - shift - size.height() / 2);
		p.drawImage(0, 0, icon);
		p.restore();
	}
	if (applyScale) {
		p.restore();
	}
}

const style::icon &SideBarButton::computeIcon() const {
	return _active
		? (_iconOverrideActive
			? *_iconOverrideActive
			: !_st.iconActive.empty()
			? _st.iconActive
			: _iconOverride
			? *_iconOverride
			: _st.icon)
		: _iconOverride
		? *_iconOverride
		: _st.icon;
}

int SideBarButton::iconLeft() const {
	return (_st.iconPosition.x() < 0)
		? (width() - computeIcon().width()) / 2
		: _st.iconPosition.x();
}

int SideBarButton::iconTop() const {
	return (_st.iconPosition.y() < 0)
		? (height() - computeIcon().height()) / 2
		: _st.iconPosition.y();
}

void SideBarButton::paintIcon(
		QPainter &p,
		QPoint position,
		int outerWidth) const {
	const auto &icon = computeIcon();
	const auto color = _active ? _st.textFgActive : _st.textFg;
	const auto rect = style::rtlrect(
		QRect(position, icon.size()),
		outerWidth);
	if (!_iconPainter || !_iconPainter(p, rect, color->c)) {
		icon.paint(p, position, outerWidth);
	}
}

void SideBarButton::validateIconCache() {
	Expects(_st.iconPosition.x() < 0);

	if (_iconCacheWidth != width()) {
		_iconCacheWidth = width();
		_iconCache = _iconCacheActive = QImage();
	}
	auto &image = _active ? _iconCacheActive : _iconCache;
	if (!image.isNull() && !_iconPainter) {
		return;
	}
	const auto &icon = computeIcon();
	if (image.isNull()) {
		const auto ratio = std::max(style::DevicePixelRatio(), 2);
		image = QImage(
			icon.size() * ratio,
			QImage::Format_ARGB32_Premultiplied);
		image.setDevicePixelRatio(ratio);
	}
	image.fill(Qt::transparent);
	{
		auto p = QPainter(&image);
		paintIcon(p, QPoint(), icon.width());
		p.setCompositionMode(QPainter::CompositionMode_Source);
		auto hq = PainterHighQualityEnabler(p);
		if (_iconCacheBadgeWidth) {
			p.setBrush(Qt::transparent);
			auto pen = QPen(Qt::transparent);
			pen.setWidth(2 * _st.badgeStroke);
			p.setPen(pen);
			const auto pillInsetX = style::ConvertScale(4);
			const auto pillInsetY = style::ConvertScale(3);
			const auto pillRect = rect().marginsRemoved(QMargins(
				pillInsetX,
				pillInsetY,
				pillInsetX,
				pillInsetY));
			const auto desiredLeft = (width() / 2) + _st.badgePosition.x();
			const auto maxRight = pillRect.isEmpty()
				? (width() - style::ConvertScale(4))
				: (pillRect.right() - style::ConvertScale(2));
			const auto pillLeft = std::min(
				desiredLeft,
				maxRight - _iconCacheBadgeWidth);
			const auto x = pillLeft - iconLeft();
			const auto y = _st.badgePosition.y() - iconTop();
			const auto r = _st.badgeHeight / 2.;
			p.drawRoundedRect(
				x,
				y,
				_iconCacheBadgeWidth,
				_st.badgeHeight,
				r,
				r);
		}
		if (_lock.locked && !_showText) {
			p.setPen(Qt::NoPen);
			p.setBrush(Qt::transparent);
			const auto shift = st::sideBarButtonLockCornerShift;
			const auto radius = (st::sideBarButtonLockSize.height() / 2)
				+ _st.badgeStroke;
			p.drawEllipse(
				QPoint(icon.width() - shift, icon.height() - shift),
				radius,
				radius);
		}
	}
}

void SideBarButton::validateLockIconCache() {
	if (!(_active ? _lock.iconCacheActive : _lock.iconCache).isNull()) {
		return;
	}
	(_active ? _lock.iconCacheActive : _lock.iconCache)
		= SideBarLockIcon(_st.textFg);
}

QImage SideBarLockIcon(const style::color &fg) {
	const auto &size = st::sideBarButtonLockSize;
	const auto arcPen = QPen(
		fg,
		// Use a divider to get 1.5.
		st::sideBarButtonLockPenWidth
			/ float64(st::sideBarButtonLockPenWidthDivider),
		Qt::SolidLine,
		Qt::SquareCap,
		Qt::RoundJoin);
	auto image = QImage(
		size * style::DevicePixelRatio(),
		QImage::Format_ARGB32_Premultiplied);
	image.setDevicePixelRatio(style::DevicePixelRatio());
	image.fill(Qt::transparent);
	{
		auto p = QPainter(&image);
		auto hq = PainterHighQualityEnabler(p);

		const auto &arcOffset = st::sideBarButtonLockArcOffset;
		const auto arcWidth = size.width() - arcOffset * 2;
		const auto &arcHeight = st::sideBarButtonLockArcHeight;

		const auto blockRectWidth = size.width();
		const auto blockRectHeight = st::sideBarButtonLockBlockHeight;
		const auto blockRectTop = size.height() - blockRectHeight;

		const auto blockRect = QRectF(
			(size.width() - blockRectWidth) / 2,
			blockRectTop,
			blockRectWidth,
			blockRectHeight);
		const auto lineHeight = -(blockRect.y() - arcHeight)
			+ arcPen.width() / 2.;

		p.setPen(Qt::NoPen);
		p.setBrush(fg);
		{
			p.drawRoundedRect(blockRect, 2, 2);
		}

		p.translate(size.width() - arcOffset, blockRect.y());

		p.setPen(arcPen);
		const auto rLine = QLineF(0, 0, 0, lineHeight);
		const auto lLine = rLine.translated(-arcWidth, 0);
		p.drawLine(rLine);
		p.drawLine(lLine);

		p.drawArc(
			-arcWidth,
			-arcHeight - arcPen.width() / 2.,
			arcWidth,
			arcHeight * 2,
			0,
			180 * 16);
	}
	return image;
}

} // namespace Ui
