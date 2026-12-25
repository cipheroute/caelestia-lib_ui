// This file is part of Desktop App Toolkit,
// a set of libraries for developing nice desktop applications.
//
// For license and copyright information please follow this link:
// https://github.com/desktop-app/legal/blob/master/LEGAL
//
#include "ui/widgets/buttons.h"

#include "ui/effects/animation_value.h"
#include "ui/effects/ripple_animation.h"
#include "ui/effects/cross_animation.h"
#include "ui/effects/numbers_animation.h"
#include "ui/image/image_prepare.h"
#include "ui/text/text_utilities.h"
#include "ui/widgets/checkbox.h"
#include "ui/painter.h"
#include "ui/rect.h"
#include "ui/qt_object_factory.h"
#include "ui/round_rect.h"
#include "styles/palette.h"

#include <QtCore/QElapsedTimer>
#include <QtGui/QPainterPath>
#include <QtGui/QtEvents>
#include <QtWidgets/QAbstractScrollArea>

#include "base/flat_map.h"

#include <algorithm>
#include <cmath>

namespace Ui {
namespace {

constexpr auto kExpressiveMorphDuration = crl::time(350);

struct AncestorProps {
	std::optional<QColor> peerBg;
	std::optional<QColor> peerCard;
	std::optional<QColor> peerHover;
	std::optional<QColor> peerPress;
	std::optional<QColor> peerAccent;
	std::optional<QColor> peerContainer;
	std::optional<int> rowInsetX;
};

struct AncestorCacheEntry {
	const QWidget *parent = nullptr;
	int scale = 0;
	uint64 generation = 0;
	AncestorProps props;
};

uint64 sAncestorCacheGen = 1;
base::flat_map<const QWidget*, AncestorCacheEntry> sAncestorCache;

[[nodiscard]] std::optional<QColor> ReadColorProp(
		const QWidget *w,
		const char *prop) {
	const auto v = w->property(prop);
	if (v.canConvert<QColor>()) {
		const auto c = v.value<QColor>();
		if (c.isValid()) {
			return c;
		}
	}
	return std::nullopt;
}

[[nodiscard]] std::optional<int> ReadIntProp(
		const QWidget *w,
		const char *prop) {
	const auto v = w->property(prop);
	if (v.isValid() && v.canConvert<int>()) {
		bool ok = false;
		const auto val = v.toInt(&ok);
		if (ok) {
			return val;
		}
	}
	return std::nullopt;
}

[[nodiscard]] AncestorProps ResolveAncestorProps(const QWidget &widget) {
	const auto parent = widget.parentWidget();
	const auto scale = style::Scale();
	const auto it = sAncestorCache.find(&widget);
	if (it != sAncestorCache.end()) {
		const auto &entry = it->second;
		if (entry.parent == parent
			&& entry.scale == scale
			&& entry.generation == sAncestorCacheGen) {
			return entry.props;
		}
	}
	auto props = AncestorProps{};
	for (auto *w = &widget; w; w = w->parentWidget()) {
		if (!props.peerBg) {
			props.peerBg = ReadColorProp(w, "caelestia_peer_bg");
		}
		if (!props.peerCard) {
			props.peerCard = ReadColorProp(w, "caelestia_peer_card");
		}
		if (!props.peerHover) {
			props.peerHover = ReadColorProp(w, "caelestia_peer_hover");
		}
		if (!props.peerPress) {
			props.peerPress = ReadColorProp(w, "caelestia_peer_press");
		}
		if (!props.peerAccent) {
			props.peerAccent = ReadColorProp(w, "caelestia_peer_accent");
		}
		if (!props.peerContainer) {
			props.peerContainer = ReadColorProp(w, "caelestia_peer_container");
		}
		if (!props.rowInsetX) {
			props.rowInsetX = ReadIntProp(w, "caelestia_row_inset_x");
		}
	}
	if (it != sAncestorCache.end()) {
		it->second = AncestorCacheEntry{
			.parent = parent,
			.scale = scale,
			.generation = sAncestorCacheGen,
			.props = props,
		};
		return it->second.props;
	}
	const auto [inserted, _] = sAncestorCache.emplace(
		&widget,
		AncestorCacheEntry{
			.parent = parent,
			.scale = scale,
			.generation = sAncestorCacheGen,
			.props = props,
		});
	const auto key = &widget;
	QObject::connect(key, &QObject::destroyed, key, [key] {
		sAncestorCache.erase(key);
	});
	return inserted->second.props;
}

[[nodiscard]] bool ShouldPaintExpressiveRowPill(const QWidget &widget) {
	return anim::ExpressiveEnabled()
		&& (widget.width() > style::ConvertScale(140))
		&& (widget.height() >= style::ConvertScale(32));
}

[[nodiscard]] bool IsExpressiveIconActionButton(
		const QWidget &widget,
		int rippleAreaSize) {
	return anim::ExpressiveEnabled()
		&& (widget.width() >= style::ConvertScale(32))
		&& (widget.height() >= style::ConvertScale(32))
		&& (std::abs(widget.width() - widget.height()) <= style::ConvertScale(16))
		&& (rippleAreaSize > 0);
}

[[nodiscard]] int ExpressiveRowInsetX(const QWidget &widget) {
	return std::max(
		0,
		ResolveAncestorProps(widget).rowInsetX
			.value_or(style::ConvertScale(14)));
}

[[nodiscard]] QRect ExpressiveRowPillRect(const QWidget &widget) {
	const auto insetX = ExpressiveRowInsetX(widget);
	const auto insetY = style::ConvertScale(1);
	return widget.rect().marginsRemoved(QMargins(insetX, insetY, insetX, insetY));
}

[[nodiscard]] QRectF ComputeExpressiveIconPillRect(
		const QWidget &button,
		const style::IconButton &st,
		const style::icon *icon,
		bool pinChip,
		bool hasPeerContainer) {
	const auto maxAllowed = std::min(button.width(), button.height());
	const auto targetCap = pinChip
		? style::ConvertScale(32)
		: hasPeerContainer
		? style::ConvertScale(32)
		: style::ConvertScale(36);
	const auto margin = hasPeerContainer
		? style::ConvertScale(8)
		: style::ConvertScale(4);
	const auto minPill = style::ConvertScale(26);
	const auto pillSize = (maxAllowed <= minPill)
		? maxAllowed
		: std::min(targetCap, std::max(minPill, maxAllowed - margin));
	if (pillSize <= 0 || !icon) {
		return QRectF();
	}
	auto position = st.iconPosition;
	if (position.x() < 0) {
		position.setX((button.width() - icon->width()) / 2);
	}
	if (position.y() < 0) {
		position.setY((button.height() - icon->height()) / 2);
	}
	const auto iconRect = style::rtlrect(
		QRect(position, icon->size()),
		button.width());
	const auto cx = iconRect.x() + iconRect.width() / 2.;
	const auto cy = iconRect.y() + iconRect.height() / 2.;
	const auto sizeF = float64(pillSize);
	const auto maxLeft = std::max(0., float64(button.width() - pillSize));
	const auto maxTop = std::max(0., float64(button.height() - pillSize));
	const auto pillLeft = std::clamp(cx - sizeF / 2., 0., maxLeft);
	const auto pillTop = std::clamp(cy - sizeF / 2., 0., maxTop);
	return QRectF(pillLeft, pillTop, sizeF, sizeF);
}

[[nodiscard]] QPainterPath ConnectedRoundedRectPath(
		const QRectF &rect,
		float64 topRadius,
		float64 bottomRadius) {
	auto path = QPainterPath();
	if (rect.isEmpty()) {
		return path;
	}
	const auto maxHalfW = rect.width() / 2.;
	auto topR = std::clamp(topRadius, 0., maxHalfW);
	auto bottomR = std::clamp(bottomRadius, 0., maxHalfW);
	if (topR + bottomR > rect.height() && (topR + bottomR) > 0.) {
		const auto scale = rect.height() / (topR + bottomR);
		topR *= scale;
		bottomR *= scale;
	}

	const auto left = rect.left();
	const auto top = rect.top();
	const auto right = rect.right();
	const auto bottom = rect.bottom();

	path.moveTo(left + topR, top);
	path.lineTo(right - topR, top);
	if (topR > 0.) {
		path.arcTo(
			right - 2. * topR,
			top,
			2. * topR,
			2. * topR,
			90.,
			-90.);
	}
	path.lineTo(right, bottom - bottomR);
	if (bottomR > 0.) {
		path.arcTo(
			right - 2. * bottomR,
			bottom - 2. * bottomR,
			2. * bottomR,
			2. * bottomR,
			0.,
			-90.);
	}
	path.lineTo(left + bottomR, bottom);
	if (bottomR > 0.) {
		path.arcTo(
			left,
			bottom - 2. * bottomR,
			2. * bottomR,
			2. * bottomR,
			270.,
			-90.);
	}
	path.lineTo(left, top + topR);
	if (topR > 0.) {
		path.arcTo(
			left,
			top,
			2. * topR,
			2. * topR,
			180.,
			-90.);
	}
	path.closeSubpath();
	return path;
}

[[nodiscard]] QPainterPath ExpressiveRowPlaquePath(
		const QWidget &widget,
		float64 hoverVal,
		float64 pressVal) {
	const auto insetX = ExpressiveRowInsetX(widget);
	const auto pillRect = ExpressiveRowPillRect(widget);
	if (pillRect.isEmpty()) {
		return {};
	}
	const QWidget *scope = &widget;
	for (auto level = 0; level < 6; ++level) {
		const auto parent = scope->parentWidget();
		if (!parent
			|| parent->isWindow()
			|| qobject_cast<const QAbstractScrollArea*>(parent)) {
			break;
		}
		scope = parent;
		if (const auto grand = parent->parentWidget()) {
			if (const auto scroll = qobject_cast<const QAbstractScrollArea*>(grand)) {
				if (scroll->viewport() == parent) {
					break;
				}
			}
		}
	}

	const auto myPos = widget.mapTo(scope, QPoint(0, 0));
	const auto myLeft = myPos.x();
	const auto myTop = myPos.y();
	const auto myWidth = widget.width();
	const auto myHeight = widget.height();
	const auto myBottom = myTop + myHeight;

	struct AdjCacheEntry {
		uint64 gen = 0;
		int myTop = 0;
		int myWidth = 0;
		int myHeight = 0;
		int scopeHeight = 0;
		int scopeChildCount = 0;
		bool prevAdjacent = false;
		bool nextAdjacent = false;
		qint64 timestamp = 0;
	};
	static QElapsedTimer sAdjClock;
	if (!sAdjClock.isValid()) {
		sAdjClock.start();
	}
	static base::flat_map<const QWidget*, AdjCacheEntry> sAdjCache;
	const auto nowMs = sAdjClock.elapsed();
	const auto scopeH = scope->height();
	const auto scopeChildren = int(scope->children().size());

	auto prevAdjacent = false;
	auto nextAdjacent = false;
	auto cacheHit = false;
	if (const auto it = sAdjCache.find(&widget); it != sAdjCache.end()) {
		const auto &c = it->second;
		if (c.gen == sAncestorCacheGen
			&& c.myTop == myTop
			&& c.myWidth == myWidth
			&& c.myHeight == myHeight
			&& c.scopeHeight == scopeH
			&& c.scopeChildCount == scopeChildren
			&& (nowMs - c.timestamp) < 250) {
			prevAdjacent = c.prevAdjacent;
			nextAdjacent = c.nextAdjacent;
			cacheHit = true;
		}
	}
	if (!cacheHit) {
		const auto minRowWidth = style::ConvertScale(140);
		const auto minRowHeight = style::ConvertScale(32);
		const auto alignToleranceX = style::ConvertScale(20);
		const auto alignToleranceW = style::ConvertScale(36);
		const auto adjacentGap = style::ConvertScale(6);

		const auto collect = [&](auto &&self, const QWidget *container) -> void {
			for (const auto child : container->children()) {
				const auto childWidget = qobject_cast<const QWidget*>(child);
				if (!childWidget
					|| childWidget == &widget
					|| childWidget->isWindow()
					|| childWidget->isHidden()
					|| childWidget->width() <= 0
					|| childWidget->height() <= 0) {
					continue;
				}
				const auto isTransitionRow = childWidget->property("caelestia_transition_row").toBool();
				if (isTransitionRow || dynamic_cast<const AbstractButton*>(childWidget)) {
					if (childWidget->width() > minRowWidth
						&& (isTransitionRow || childWidget->height() >= minRowHeight)) {
						const auto sibPos = childWidget->mapTo(scope, QPoint(0, 0));
						const auto sibLeft = sibPos.x();
						const auto sibTop = sibPos.y();
						const auto sibWidth = childWidget->width();
						const auto sibBottom = sibTop + childWidget->height();
						if (std::abs(sibLeft - myLeft) <= alignToleranceX
							&& std::abs(sibWidth - myWidth) <= alignToleranceW) {
							if (std::abs(sibBottom - myTop) <= adjacentGap) {
								prevAdjacent = true;
							}
							if (std::abs(myBottom - sibTop) <= adjacentGap) {
								nextAdjacent = true;
							}
						}
						if (prevAdjacent && nextAdjacent) {
							return;
						}
						continue;
					}
				}
				self(self, childWidget);
				if (prevAdjacent && nextAdjacent) {
					return;
				}
			}
		};
		collect(collect, scope);
		const auto hadEntry = (sAdjCache.find(&widget) != sAdjCache.end());
		sAdjCache[&widget] = AdjCacheEntry{
			.gen = sAncestorCacheGen,
			.myTop = myTop,
			.myWidth = myWidth,
			.myHeight = myHeight,
			.scopeHeight = scopeH,
			.scopeChildCount = scopeChildren,
			.prevAdjacent = prevAdjacent,
			.nextAdjacent = nextAdjacent,
			.timestamp = nowMs,
		};
		if (!hadEntry) {
			const auto key = &widget;
			QObject::connect(key, &QObject::destroyed, key, [key] {
				sAdjCache.erase(key);
			});
		}
	}

	const auto outerRadius = (!prevAdjacent && !nextAdjacent)
		? std::min(float64(style::ConvertScale(14)), pillRect.height() * 0.34)
		: float64(
			(insetX <= style::ConvertScale(10))
				? style::ConvertScale(14)
				: style::ConvertScale(18));
	const auto innerIdle = float64(style::ConvertScale(4));
	const auto innerHover = float64(style::ConvertScale(12));
	const auto pressRadius = float64(style::ConvertScale(8));
	const auto baseTop = prevAdjacent ? innerIdle : outerRadius;
	const auto hoverTop = prevAdjacent ? innerHover : outerRadius;
	const auto baseBottom = nextAdjacent ? innerIdle : outerRadius;
	const auto hoverBottom = nextAdjacent ? innerHover : outerRadius;
	const auto topAfterHover = baseTop + (hoverTop - baseTop) * hoverVal;
	const auto topRadius = topAfterHover + (pressRadius - topAfterHover) * pressVal;
	const auto bottomAfterHover = baseBottom + (hoverBottom - baseBottom) * hoverVal;
	const auto bottomRadius = bottomAfterHover + (pressRadius - bottomAfterHover) * pressVal;
	return ConnectedRoundedRectPath(QRectF(pillRect), topRadius, bottomRadius);
}

[[nodiscard]] const QWidget *FindSplitToggleOwner(const QWidget &widget) {
	if (!anim::ExpressiveEnabled()
		|| ShouldPaintExpressiveRowPill(widget)
		|| widget.width() < style::ConvertScale(40)
		|| widget.height() < style::ConvertScale(32)) {
		return nullptr;
	}
	const auto parent = widget.parentWidget();
	if (!parent) {
		return nullptr;
	}
	const auto myY = widget.y();
	const auto myH = widget.height();
	const auto myRight = widget.x() + widget.width();
	for (const auto child : parent->children()) {
		const auto sib = qobject_cast<const QWidget*>(child);
		if (!sib
			|| sib == &widget
			|| sib->isHidden()
			|| sib->y() != myY
			|| sib->height() != myH
			|| (sib->x() + sib->width()) != myRight
			|| !ShouldPaintExpressiveRowPill(*sib)) {
			continue;
		}
		if (dynamic_cast<const SettingsButton*>(sib)) {
			return sib;
		}
	}
	return nullptr;
}

[[nodiscard]] QPainterPath ExpressiveSplitTogglePlaquePath(
		const QWidget &widget,
		const QWidget &owner) {
	return ExpressiveRowPlaquePath(owner, 0., 0.).translated(
		owner.x() - widget.x(),
		owner.y() - widget.y());
}

void UpdateMorphAnimations(
		Ui::Animations::Simple &hoverAnim,
		Ui::Animations::Simple &pressAnim,
		bool enabled,
		bool over,
		bool wasOver,
		bool down,
		bool wasDown,
		const Fn<void()> &update) {
	if (!enabled) {
		hoverAnim.stop();
		pressAnim.stop();
		return;
	}
	if (over != wasOver) {
		const auto from = hoverAnim.animating()
			? std::clamp(hoverAnim.value(wasOver ? 1. : 0.), 0., 1.)
			: (wasOver ? 1. : 0.);
		hoverAnim.start(
			update,
			from,
			over ? 1. : 0.,
			kExpressiveMorphDuration,
			anim::transition(anim::expressiveSpatial));
	}
	if (down != wasDown) {
		const auto from = pressAnim.animating()
			? std::clamp(pressAnim.value(wasDown ? 1. : 0.), 0., 1.)
			: (wasDown ? 1. : 0.);
		pressAnim.start(
			update,
			from,
			down ? 1. : 0.,
			kExpressiveMorphDuration,
			anim::transition(anim::expressiveSpatial));
	}
}

struct ButtonMorphState {
	Ui::Animations::Simple hover;
	Ui::Animations::Simple press;
};

base::flat_map<const AbstractButton*, ButtonMorphState*> sButtonMorphs;

[[nodiscard]] ButtonMorphState *FindButtonMorph(
		const AbstractButton *button) {
	const auto i = sButtonMorphs.find(button);
	return (i != end(sButtonMorphs)) ? i->second : nullptr;
}

[[nodiscard]] ButtonMorphState *EnsureButtonMorph(AbstractButton *button) {
	if (const auto existing = FindButtonMorph(button)) {
		return existing;
	}
	const auto state = button->lifetime().make_state<ButtonMorphState>();
	sButtonMorphs.emplace(button, state);
	button->lifetime().add([button] {
		sButtonMorphs.erase(button);
	});
	return state;
}

class SimpleRippleButton : public RippleButton {
public:
	using RippleButton::RippleButton;

protected:
	QPoint prepareRippleStartPosition() const override final {
		const auto result = mapFromGlobal(QCursor::pos());
		return rect().contains(result)
			? result
			: DisabledRippleStartPosition();
	}

};

class SimpleCircleButton final : public SimpleRippleButton {
public:
	using SimpleRippleButton::SimpleRippleButton;

protected:
	QImage prepareRippleMask() const override final {
		return RippleAnimation::EllipseMask(size());
	}

};

class SimpleRoundButton final : public SimpleRippleButton {
public:
	using SimpleRippleButton::SimpleRippleButton;

protected:
	QImage prepareRippleMask() const override final {
		const auto radius = std::min(
			st::buttonRadius,
			std::min(width(), height()) / 2);
		return RippleAnimation::RoundRectMask(size(), std::max(0, radius));
	}

};

} // namespace

LinkButton::LinkButton(
	QWidget *parent,
	const QString &text,
	const style::LinkButton &st)
: AbstractButton(parent)
, _st(st)
, _text(text)
, _textWidth(st.font->width(_text)) {
	resizeToText();
	setCursor(style::cur_pointer);
}

void LinkButton::paintEvent(QPaintEvent *e) {
	auto p = QPainter(this);

	const auto expressive = anim::ExpressiveEnabled();
	const auto morph = expressive ? FindButtonMorph(this) : nullptr;
	const auto hoverVal = expressive
		? std::clamp(
			morph
				? morph->hover.value((isOver() && !isDisabled()) ? 1. : 0.)
				: ((isOver() && !isDisabled()) ? 1. : 0.),
			0.,
			1.)
		: (isOver() ? 1. : 0.);
	const auto pressVal = expressive
		? std::clamp(
			morph
				? morph->press.value((isDown() && !isDisabled()) ? 1. : 0.)
				: ((isDown() && !isDisabled()) ? 1. : 0.),
			0.,
			1.)
		: (isDown() ? 1. : 0.);
	if (expressive && (hoverVal > 0.005 || pressVal > 0.005)) {
		const auto color = _textFgOverride.value_or(_st.overColor->c);
		const auto r = float64(height()) / 2.0;
		auto hq = PainterHighQualityEnabler(p);
		p.setPen(Qt::NoPen);
		p.setBrush(anim::with_alpha(
			color,
			std::clamp(0.10 * hoverVal + 0.08 * pressVal, 0., 1.)));
		p.drawRoundedRect(QRectF(rect()), r, r);
	}

	const auto &font = (isOver() ? _st.overFont : _st.font);
	const auto pen = _textFgOverride.has_value()
		? QPen(*_textFgOverride)
		: expressive
		? QPen(anim::color(_st.color->c, _st.overColor->c, hoverVal))
		: (isOver() ? _st.overColor : _st.color);
	p.setFont(font);
	p.setPen(pen);
	const auto left = _st.padding.left();
	const auto top = _st.padding.top() + font->ascent;
	if (width() < naturalWidth()) {
		const auto available = width() - left - _st.padding.right();
		p.drawText(left, top, font->elided(_text, available));
	} else {
		p.drawText(left, top, _text);
	}
}

void LinkButton::setText(const QString &text) {
	_text = text;
	_textWidth = _st.font->width(_text);
	accessibilityNameChanged();
	resizeToText();
	update();
}

void LinkButton::resizeToText() {
	setNaturalWidth(_st.padding.left() + _textWidth + _st.padding.right());
}

int LinkButton::resizeGetHeight(int newWidth) {
	return _st.padding.top() + _st.font->height + _st.padding.bottom();
}

void LinkButton::setColorOverride(std::optional<QColor> textFg) {
	_textFgOverride = textFg;
	update();
}

void LinkButton::onStateChanged(State was, StateChangeSource source) {
	if (const auto morph = EnsureButtonMorph(this)) {
		const auto wasEnabled = !(was & StateFlag::Disabled);
		const auto nowEnabled = !isDisabled();
		UpdateMorphAnimations(
			morph->hover,
			morph->press,
			anim::ExpressiveEnabled(),
			isOver() && nowEnabled,
			static_cast<bool>(was & StateFlag::Over) && wasEnabled,
			isDown() && nowEnabled,
			static_cast<bool>(was & StateFlag::Down) && wasEnabled,
			[this] { update(); });
	}
	update();
}

RippleButton::RippleButton(QWidget *parent, const style::RippleAnimation &st)
: AbstractButton(parent)
, _st(st) {
}

void RippleButton::clearState() {
	AbstractButton::clearState();
	finishAnimating();
}

void RippleButton::finishAnimating() {
	if (_ripple) {
		_ripple.reset();
		update();
	}
}

void RippleButton::setForceRippled(
		bool rippled,
		anim::type animated) {
	if (_forceRippled != rippled) {
		_forceRippled = rippled;
		if (_forceRippled) {
			_forceRippledSubscription = style::PaletteChanged(
			) | rpl::filter([=] {
				return _ripple != nullptr;
			}) | rpl::on_next([=] {
				_ripple->forceRepaint();
			});
			ensureRipple();
			if (_ripple->empty()) {
				_ripple->addFading();
			} else {
				_ripple->lastUnstop();
			}
		} else {
			if (_ripple) {
				_ripple->lastStop();
			}
			_forceRippledSubscription.destroy();
		}
	}
	if (animated == anim::type::instant && _ripple) {
		_ripple->lastFinish();
	}
	update();
}

void RippleButton::paintRipple(
		QPainter &p,
		const QPoint &point,
		const QColor *colorOverride) {
	paintRipple(p, point.x(), point.y(), colorOverride);
}

void RippleButton::paintRipple(QPainter &p, int x, int y, const QColor *colorOverride) {
	if (_ripple) {
		_ripple->paint(p, x, y, width(), colorOverride);
		if (_ripple->empty()) {
			_ripple.reset();
		}
	}
}

void RippleButton::onStateChanged(State was, StateChangeSource source) {
	update();

	auto wasDown = static_cast<bool>(was & StateFlag::Down);
	auto down = isDown();
	if (!_st.showDuration || down == wasDown || _forceRippled) {
		return;
	}

	if (down && (source == StateChangeSource::ByPress)) {
		// Start a ripple only from mouse press.
		auto position = prepareRippleStartPosition();
		if (position != DisabledRippleStartPosition()) {
			ensureRipple();
			_ripple->add(position);
		}
	} else if (!down && _ripple) {
		// Finish ripple anyway.
		_ripple->lastStop();
	}
}

void RippleButton::ensureRipple() {
	if (!_ripple) {
		_ripple = std::make_unique<RippleAnimation>(_st, prepareRippleMask(), [this] { update(); });
	}
}

QImage RippleButton::prepareRippleMask() const {
	return RippleAnimation::RectMask(size());
}

QPoint RippleButton::prepareRippleStartPosition() const {
	return mapFromGlobal(QCursor::pos());
}

RippleButton::~RippleButton() = default;

FlatButton::FlatButton(
	QWidget *parent,
	const QString &text,
	const style::FlatButton &st)
: RippleButton(parent, st.ripple)
, _text(text)
, _st(st) {
	if (_st.width < 0) {
		_width = textWidth() - _st.width;
	} else if (!_st.width) {
		_width = textWidth() + _st.height - _st.font->height;
	} else {
		_width = _st.width;
	}
	resize(_width, _st.height);
}

void FlatButton::setText(const QString &text) {
	_text = text;
	accessibilityNameChanged();
	update();
}

void FlatButton::setWidth(int w) {
	_width = w;
	if (_width < 0) {
		_width = textWidth() - _st.width;
	} else if (!_width) {
		_width = textWidth() + _st.height - _st.font->height;
	}
	resize(_width, height());
}

void FlatButton::setColorOverride(std::optional<QColor> color) {
	_colorOverride = color;
	update();
}

int32 FlatButton::textWidth() const {
	return _st.font->width(_text);
}

void FlatButton::onStateChanged(State was, StateChangeSource source) {
	RippleButton::onStateChanged(was, source);
	if (const auto morph = EnsureButtonMorph(this)) {
		const auto wasEnabled = !(was & StateFlag::Disabled);
		const auto nowEnabled = !isDisabled();
		UpdateMorphAnimations(
			morph->hover,
			morph->press,
			anim::ExpressiveEnabled(),
			isOver() && nowEnabled,
			static_cast<bool>(was & StateFlag::Over) && wasEnabled,
			isDown() && nowEnabled,
			static_cast<bool>(was & StateFlag::Down) && wasEnabled,
			[this] { update(); });
	}
	update();
}

void FlatButton::paintEvent(QPaintEvent *e) {
	QPainter p(this);

	const auto inner = QRect(0, height() - _st.height, width(), _st.height);
	const auto over = isOver();
	const auto down = isDown();
	const auto expressive = anim::ExpressiveEnabled();
	const auto morph = expressive ? FindButtonMorph(this) : nullptr;
	const auto hoverVal = expressive
		? std::clamp(
			morph
				? morph->hover.value((over && !isDisabled()) ? 1. : 0.)
				: ((over && !isDisabled()) ? 1. : 0.),
			0.,
			1.)
		: (over ? 1. : 0.);
	const auto pressVal = expressive
		? std::clamp(
			morph
				? morph->press.value((down && !isDisabled()) ? 1. : 0.)
				: ((down && !isDisabled()) ? 1. : 0.),
			0.,
			1.)
		: (down ? 1. : 0.);
	if (expressive
		&& inner.height() >= style::ConvertScale(32)
		&& inner.width() >= style::ConvertScale(64)) {
		p.fillRect(rect(), st::topBarBg);
		const auto pillRect = inner.marginsRemoved(QMargins(
			style::ConvertScale(12),
			style::ConvertScale(5),
			style::ConvertScale(12),
			style::ConvertScale(5)));
		if (!pillRect.isEmpty()) {
			const auto maxR = std::max(
				0.0,
				std::min(pillRect.width(), pillRect.height()) / 2.0);
			const auto pressR = std::min(
				float64(style::ConvertScale(12)),
				maxR);
			const auto r = std::clamp(
				maxR + (pressR - maxR) * pressVal,
				0.0,
				maxR);
			const auto srgbLuma = [](const QColor &c) {
				const auto lin = [](float64 v) {
					const auto u = std::clamp(v, 0.0, 1.0);
					return (u <= 0.03928) ? (u / 12.92) : std::pow((u + 0.055) / 1.055, 2.4);
				};
				return 0.2126 * lin(c.redF())
					+ 0.7152 * lin(c.greenF())
					+ 0.0722 * lin(c.blueF());
			};
			const auto neutralPill = anim::color(
				st::boxBg->c,
				st::windowBgOver->c,
				0.80);
			const auto la = srgbLuma(_st.color->c);
			const auto lb = srgbLuma(neutralPill);
			const auto neutralContrast = (std::max(la, lb) + 0.05)
				/ (std::min(la, lb) + 0.05);
			const auto isAccent = (_st.bgColor->c.hslSaturationF() > 0.35)
				|| (neutralContrast < 3.5);
			const auto basePill = isAccent
				? _st.bgColor->c
				: neutralPill;
			const auto overPill = isAccent
				? _st.overBgColor->c
				: st::windowBgOver->c;
			const auto fill = anim::color(basePill, overPill, hoverVal);

			PainterHighQualityEnabler hq(p);
			p.setPen(Qt::NoPen);
			p.setBrush(fill);
			p.drawRoundedRect(QRectF(pillRect), r, r);

			auto rim = st::windowFg->c;
			rim.setAlpha(std::clamp(
				int(std::lround(16.0 + 12.0 * hoverVal + 8.0 * pressVal)),
				0,
				255));
			p.setPen(QPen(rim, 1.0));
			p.setBrush(Qt::NoBrush);
			p.drawRoundedRect(
				QRectF(pillRect).marginsRemoved({ 0.5, 0.5, 0.5, 0.5 }),
				std::max(0.0, r - 0.5),
				std::max(0.0, r - 0.5));
			p.setPen(Qt::NoPen);

			if (hasRipple()) {
				QPainterPath clipPath;
				clipPath.addRoundedRect(QRectF(pillRect), r, r);
				p.save();
				p.setClipPath(
					clipPath,
					p.hasClipping() ? Qt::IntersectClip : Qt::ReplaceClip);
				paintRipple(p, 0, 0);
				p.restore();
			}
		}
	} else {
		p.fillRect(inner, over ? _st.overBgColor : _st.bgColor);
		paintRipple(p, 0, 0);
	}

	p.setFont(over ? _st.overFont : _st.font);
	p.setRenderHint(QPainter::TextAntialiasing);
	if (_colorOverride) {
		p.setPen(*_colorOverride);
	} else if (expressive) {
		p.setPen(anim::color(_st.color->c, _st.overColor->c, hoverVal));
	} else {
		p.setPen(over ? _st.overColor : _st.color);
	}

	const auto textRect = inner.marginsRemoved(
		_textMargins
	).marginsRemoved(
		{ 0, _st.textTop, 0, 0 }
	);
	p.drawText(textRect, _text, style::al_top);
}

void FlatButton::setTextMargins(QMargins margins) {
	_textMargins = margins;
	update();
}

RoundButton::RoundButton(
	QWidget *parent,
	rpl::producer<QString> text,
	const style::RoundButton &st)
: RippleButton(parent, st.ripple)
, _textFull(std::move(text) | rpl::map(Text::WithEntities))
, _st(st)
, _roundRect(st.radius ? st.radius : st::buttonRadius, _st.textBg)
, _roundRectOver(st.radius ? st.radius : st::buttonRadius, _st.textBgOver)
, _fullRadius(st.fullRadius) {
	_textFull.value(
	) | rpl::on_next([=](const TextWithEntities &text) {
		accessibilityNameChanged();
		resizeToText(text);
	}, lifetime());
}

void RoundButton::setTextTransform(RoundButtonTextTransform transform) {
	_transform = transform;
	resizeToText(_textFull.current());
}

void RoundButton::setText(rpl::producer<QString> text) {
	_textFull = std::move(text) | rpl::map(Text::WithEntities);
}

void RoundButton::setText(rpl::producer<TextWithEntities> text) {
	_textFull = std::move(text);
}

void RoundButton::setContext(const Text::MarkedContext &context) {
	_context = context;
	resizeToText(_textFull.current());
}

void RoundButton::setNumbersText(const QString &numbersText, int numbers) {
	if (numbersText.isEmpty()) {
		_numbers.reset();
	} else {
		if (!_numbers) {
			const auto &font = _st.style.font;
			_numbers = std::make_unique<NumbersAnimation>(font, [this] {
				numbersAnimationCallback();
			});
		}
		_numbers->setText(numbersText, numbers);
	}
	resizeToText(_textFull.current());
}

void RoundButton::setWidthChangedCallback(Fn<void()> callback) {
	if (!_numbers) {
		const auto &font = _st.style.font;
		_numbers = std::make_unique<NumbersAnimation>(font, [this] {
			numbersAnimationCallback();
		});
	}
	_numbers->setWidthChangedCallback(std::move(callback));
}

void RoundButton::setBrushOverride(std::optional<QBrush> brush) {
	_brushOverride = std::move(brush);
	update();
}

void RoundButton::setRippleOverride(std::optional<QColor> color) {
	_rippleOverride = std::move(color);
	update();
}

void RoundButton::setPenOverride(std::optional<QPen> pen) {
	_penOverride = std::move(pen);
	update();
}

void RoundButton::setTextFgOverride(std::optional<QColor> textFg) {
	_textFgOverride = std::move(textFg);
	update();
}

void RoundButton::setIconOverride(const style::icon *icon) {
	_iconOverride = icon;
	update();
}

void RoundButton::finishNumbersAnimation() {
	if (_numbers) {
		_numbers->finishAnimating();
	}
}

void RoundButton::numbersAnimationCallback() {
	resizeToText(_textFull.current());
}

void RoundButton::setFullWidth(int newFullWidth) {
	_fullWidthOverride = newFullWidth;
	resizeToText(_textFull.current());
}

void RoundButton::setFullRadius(bool enabled) {
	_fullRadius = enabled;
	update();
}

void RoundButton::setCornerRadii(
		int topLeft,
		int topRight,
		int bottomLeft,
		int bottomRight) {
	_cornerRadii = { { topLeft, topRight, bottomLeft, bottomRight } };
	update();
}

void RoundButton::resizeToText(const TextWithEntities &text) {
	if (_transform == RoundButtonTextTransform::ToUpper) {
		_text.setMarkedText(
			_st.style,
			{ Text::Upper(text.text), text.entities },
			kMarkupTextOptions,
			_context);
	} else {
		_text.setMarkedText(_st.style, text, kMarkupTextOptions, _context);
	}
	int innerWidth = _text.maxWidth() + addedWidth();
	if (_fullWidthOverride > 0) {
		const auto padding = _fullRadius
			? (_st.padding.left() + _st.padding.right())
			: 0;
		resize(
			_fullWidthOverride + padding,
			_st.height + _st.padding.top() + _st.padding.bottom());
	} else if (_fullWidthOverride < 0) {
		resize(
			innerWidth - _fullWidthOverride,
			_st.height + _st.padding.top() + _st.padding.bottom());
	} else if (_st.width <= 0) {
		resize(
			innerWidth - _st.width + _st.padding.left() + _st.padding.right(),
			_st.height + _st.padding.top() + _st.padding.bottom());
	} else {
		resize(
			_st.width + _st.padding.left() + _st.padding.right(),
			_st.height + _st.padding.top() + _st.padding.bottom());
	}
	setNaturalWidth(width());

	update();
}

int RoundButton::addedWidth() const {
	auto result = 0;
	if (_numbers) {
		result += (result ? _st.numbersSkip : 0) + _numbers->countWidth();
	}
	if (!_st.icon.empty() && _st.iconPosition.x() < 0) {
		result += _st.icon.width() - _st.iconPosition.x();
	}
	return result;
}

int RoundButton::contentWidth() const {
	auto result = _text.maxWidth() + addedWidth();
	if (_fullWidthOverride < 0) {
		return result;
	} else if (_fullWidthOverride > 0) {
		const auto padding = _fullRadius
			? (_st.padding.left() + _st.padding.right())
			: 0;
		const auto delta = _st.height - _st.style.font->height;
		if (_fullWidthOverride < result + delta) {
			return std::max(_fullWidthOverride - delta - padding, 1);
		}
	}
	return std::min(
		result,
		width() - _st.padding.left() - _st.padding.right());
}

void RoundButton::paintEvent(QPaintEvent *e) {
	auto p = QPainter(this);

	auto innerWidth = contentWidth();
	auto rounded = rect().marginsRemoved(_st.padding);
	if (_fullWidthOverride < 0) {
		rounded = QRect(0, rounded.top(), innerWidth - _fullWidthOverride, rounded.height());
	}
	const auto fill = myrtlrect(rounded);
	const auto expressive = anim::ExpressiveEnabled();
	const auto hoverVal = expressive
		? std::clamp(
			_a_morphHover.value((isOver() && !isDisabled()) ? 1. : 0.),
			0.,
			1.)
		: 0.;
	const auto pressVal = expressive
		? std::clamp(
			_a_morphPress.value((isDown() && !isDisabled()) ? 1. : 0.),
			0.,
			1.)
		: 0.;
	const auto styleRadius = _st.radius ? _st.radius : st::buttonRadius;
	const auto maxHalfExtent = std::min(rounded.width(), rounded.height()) / 2.;
	const auto boxPrimary = expressive
		&& property("caelestia_box_primary").toBool()
		&& (_st.textBg->c.alpha() == 0);
	const auto baseRadius = (_fullRadius || boxPrimary)
		? maxHalfExtent
		: std::min(float64(styleRadius), maxHalfExtent);
	const auto radius = [&]() -> float64 {
		if (!expressive) {
			return baseRadius;
		}
		const auto hoverRadius = baseRadius * 0.72;
		const auto minMorph = std::min(
			baseRadius,
			float64(style::ConvertScale(4)));
		const auto pressedRadius = std::max(minMorph, baseRadius * 0.62);
		const auto afterHover = baseRadius + (hoverRadius - baseRadius) * hoverVal;
		return std::min(
			afterHover + (pressedRadius - afterHover) * pressVal,
			maxHalfExtent);
	}();
	const auto useRoundRectFast = !_fullRadius
		&& !_cornerRadii
		&& !_brushOverride
		&& (!expressive || (hoverVal == 0. && pressVal == 0.))
		&& (maxHalfExtent >= float64(styleRadius));

	const auto drawRect = [&](const RoundRect &rect) {
		if (fill.isEmpty()) {
			return;
		}
		if (_cornerRadii) {
			auto hq = PainterHighQualityEnabler(p);
			p.setPen(_penOverride ? *_penOverride : Qt::NoPen);
			p.setBrush(_brushOverride ? *_brushOverride : rect.color()->b);
			p.drawPath(
				ComplexRoundedRectPath(
					fill,
					(*_cornerRadii)[0],
					(*_cornerRadii)[1],
					(*_cornerRadii)[2],
					(*_cornerRadii)[3]));
		} else if (!useRoundRectFast) {
			PainterHighQualityEnabler hq(p);
			p.setPen(_penOverride ? *_penOverride : Qt::NoPen);
			p.setBrush(_brushOverride ? *_brushOverride : rect.color()->b);
			p.drawRoundedRect(QRectF(fill), radius, radius);
		} else {
			rect.paint(p, fill);
		}
	};
	const auto drawClippedRipple = [&](const QColor *colorOverride) {
		if (!hasRipple() || fill.isEmpty()) {
			return;
		}
		auto clipPath = QPainterPath();
		if (_cornerRadii) {
			clipPath = ComplexRoundedRectPath(
				fill,
				(*_cornerRadii)[0],
				(*_cornerRadii)[1],
				(*_cornerRadii)[2],
				(*_cornerRadii)[3]);
		} else {
			clipPath.addRoundedRect(QRectF(fill), radius, radius);
		}
		p.save();
		auto hq = PainterHighQualityEnabler(p);
		p.setClipPath(
			clipPath,
			p.hasClipping() ? Qt::IntersectClip : Qt::ReplaceClip);
		paintRipple(p, rounded.topLeft(), colorOverride);
		p.restore();
	};
	if (_penOverride && !_rippleOverride) {
		drawClippedRipple(nullptr);
	}
	if (boxPrimary && !fill.isEmpty()) {
		auto hq = PainterHighQualityEnabler(p);
		const auto tonalFill = anim::with_alpha(
			_st.textFg->c,
			0.16 + 0.10 * hoverVal + 0.08 * pressVal);
		p.setPen(QPen(anim::with_alpha(_st.textFg->c, 0.24), 1.0));
		p.setBrush(tonalFill);
		p.drawRoundedRect(
			QRectF(fill).marginsRemoved({ 0.5, 0.5, 0.5, 0.5 }),
			std::max(0.0, radius - 0.5),
			std::max(0.0, radius - 0.5));
	} else {
		drawRect(_roundRect);
	}

	auto over = isOver();
	auto down = isDown();
	const auto overOpacity = expressive
		? std::clamp(std::max(hoverVal, pressVal), 0., 1.)
		: ((over || down) ? 1. : 0.);
	if (!boxPrimary && !_brushOverride && overOpacity > 0.005) {
		if (overOpacity < 0.999) {
			p.save();
			p.setOpacity(p.opacity() * overOpacity);
			drawRect(_roundRectOver);
			p.restore();
		} else {
			drawRect(_roundRectOver);
		}
	}

	if (!_penOverride || _rippleOverride) {
		drawClippedRipple(_rippleOverride ? &*_rippleOverride : nullptr);
	}

	const auto textTop = _st.padding.top() + _st.textTop;
	auto textLeft = _st.padding.left()
		+ ((width()
			- innerWidth
			- _st.padding.left()
			- _st.padding.right()) / 2);
	if (_fullWidthOverride < 0) {
		textLeft = -_fullWidthOverride / 2;
	}
	if (!_st.icon.empty() && _st.iconPosition.x() < 0) {
		textLeft += _st.icon.width() - _st.iconPosition.x();
	}
	const auto iconLeft = (_st.iconPosition.x() >= 0)
		? _st.iconPosition.x()
		: (textLeft + _st.iconPosition.x() - _st.icon.width());
	const auto iconTop = (_st.iconPosition.y() >= 0)
		? _st.iconPosition.y()
		: (textTop + _st.iconPosition.y());
	const auto widthForText = std::max(innerWidth - addedWidth(), 0);
	if (!_text.isEmpty()) {
		if (_textFgOverride) {
			p.setPen(*_textFgOverride);
		} else if (expressive) {
			p.setPen(anim::color(
				_st.textFg->c,
				_st.textFgOver->c,
				overOpacity));
		} else {
			p.setPen((over || down) ? _st.textFgOver : _st.textFg);
		}
		auto local = st::defaultTextPalette;
		local.linkFg = (over || down)
			? _st.numbersTextFgOver
			: _st.numbersTextFg;
		_text.draw(p, {
			.position = { textLeft, textTop },
			.availableWidth = widthForText,
			.palette = &local,
			.elisionLines = 1,
		});
	}
	if (_numbers) {
		textLeft += widthForText + (widthForText ? _st.numbersSkip : 0);
		p.setPen(expressive
			? QPen(anim::color(
				_st.numbersTextFg->c,
				_st.numbersTextFgOver->c,
				overOpacity))
			: ((over || down) ? _st.numbersTextFgOver : _st.numbersTextFg));
		_numbers->paint(p, textLeft, textTop, width());
	}
	if (!_st.icon.empty()) {
		const auto &current = _iconOverride
			? *_iconOverride
			: ((over || down) && !_st.iconOver.empty())
			? _st.iconOver
			: _st.icon;
		current.paint(p, QPoint(iconLeft, iconTop), width());
	}
}

void RoundButton::onStateChanged(State was, StateChangeSource source) {
	RippleButton::onStateChanged(was, source);

	const auto wasEnabled = !(was & StateFlag::Disabled);
	const auto nowEnabled = !isDisabled();
	UpdateMorphAnimations(
		_a_morphHover,
		_a_morphPress,
		anim::ExpressiveEnabled(),
		isOver() && nowEnabled,
		static_cast<bool>(was & StateFlag::Over) && wasEnabled,
		isDown() && nowEnabled,
		static_cast<bool>(was & StateFlag::Down) && wasEnabled,
		[this] { update(); });
}

QImage RoundButton::prepareRippleMask() const {
	auto innerWidth = contentWidth();
	auto rounded = style::rtlrect(rect().marginsRemoved(_st.padding), width());
	if (_fullWidthOverride < 0) {
		rounded = QRect(0, rounded.top(), innerWidth - _fullWidthOverride, rounded.height());
	}
	const auto maskSize = QSize(
		std::max(1, rounded.width()),
		std::max(1, rounded.height()));
	if (anim::ExpressiveEnabled() && !_cornerRadii) {
		return RippleAnimation::RectMask(maskSize);
	}
	if (_fullRadius) {
		return RippleAnimation::MaskByDrawer(maskSize, false, [&](QPainter &p) {
			const auto radius = std::min(maskSize.width(), maskSize.height()) / 2.;
			p.drawRoundedRect(QRectF(QPointF(), QSizeF(maskSize)), radius, radius);
		});
	} else if (_cornerRadii) {
		const auto &r = *_cornerRadii;
		return RippleAnimation::MaskByDrawer(maskSize, false, [&](
				QPainter &p) {
			p.drawPath(
				ComplexRoundedRectPath(
					Rect(maskSize),
					r[0],
					r[1],
					r[2],
					r[3]));
		});
	}
	const auto styleRadius = _st.radius ? _st.radius : st::buttonRadius;
	const auto radius = std::min(
		styleRadius,
		std::min(maskSize.width(), maskSize.height()) / 2);
	return RippleAnimation::RoundRectMask(maskSize, std::max(0, radius));
}

QPoint RoundButton::prepareRippleStartPosition() const {
	auto rounded = rect().marginsRemoved(_st.padding);
	if (_fullWidthOverride < 0) {
		rounded = QRect(0, rounded.top(), contentWidth() - _fullWidthOverride, rounded.height());
	}
	return mapFromGlobal(QCursor::pos()) - myrtlrect(rounded).topLeft();
}

RoundButton::~RoundButton() = default;

IconButton::IconButton(QWidget *parent, const style::IconButton &st) : RippleButton(parent, st.ripple)
, _st(st) {
	resize(_st.width, _st.height);
}

const style::IconButton &IconButton::st() const {
	return _st;
}

void IconButton::setIconOverride(const style::icon *iconOverride, const style::icon *iconOverOverride) {
	_iconOverride = iconOverride;
	_iconOverrideOver = iconOverOverride;
	update();
}

void IconButton::setIconColorOverride(std::optional<QColor> colorOverride) {
	_iconColorOverride = colorOverride;
	update();
}

void IconButton::setRippleColorOverride(const style::color *colorOverride) {
	_rippleColorOverride = colorOverride;
}

float64 IconButton::iconOverOpacity() const {
	return (isDown() || forceRippled())
		? 1.
		: _a_over.value(isOver() ? 1. : 0.);
}

void IconButton::paintEvent(QPaintEvent *e) {
	auto p = QPainter(this);

	const auto overIconOpacity = iconOverOpacity();
	const auto overIcon = [&] {
		if (_iconOverrideOver) {
			return _iconOverrideOver;
		} else if (!_st.iconOver.empty()) {
			return &_st.iconOver;
		} else if (_iconOverride) {
			return _iconOverride;
		}
		return &_st.icon;
	};
	const auto justIcon = [&] {
		if (_iconOverride) {
			return _iconOverride;
		}
		return &_st.icon;
	};
	const auto icon = (overIconOpacity == 1.) ? overIcon() : justIcon();
	auto position = _st.iconPosition;
	if (position.x() < 0) {
		position.setX((width() - icon->width()) / 2);
	}
	if (position.y() < 0) {
		position.setY((height() - icon->height()) / 2);
	}

	const auto rippleColor = _rippleColorOverride
		? &(*_rippleColorOverride)->c
		: nullptr;
	const auto customBackdrop = property("caelestia_custom_backdrop").toBool();
	const auto pinChip = property("caelestia_pin_chip").toBool();
	const auto ancestors = ResolveAncestorProps(*this);
	const auto &peerContainer = ancestors.peerContainer;
	const auto peerAccent = (!customBackdrop && !_iconColorOverride)
		? ancestors.peerAccent
		: std::optional<QColor>();

	auto iconScale = 1.0;
	auto iconAngle = 0.0;
	auto hoverVal = 0.0;
	if (!customBackdrop
		&& IsExpressiveIconActionButton(*this, _st.rippleAreaSize)) {
		const auto rawHover = _a_morphHover.value(
			(isOver() && !isDisabled()) ? 1. : 0.);
		const auto rawPress = _a_morphPress.value(
			(isDown() && !isDisabled()) ? 1. : 0.);
		hoverVal = std::clamp(rawHover, 0., 1.);
		const auto pressVal = std::clamp(rawPress, 0., 1.);

		const auto pillRect = ComputeExpressiveIconPillRect(
			*this,
			_st,
			icon,
			pinChip,
			peerContainer.has_value());
		if (!pillRect.isEmpty()) {
			const auto sizeF = pillRect.width();
			const auto ripplePos = pillRect.topLeft().toPoint();

			if (pinChip) {
				iconScale = 1.0 + 0.14 * rawHover - 0.10 * rawPress;
				iconAngle = -14.0 * rawHover;
				const auto r = std::min(
					sizeF / 2.,
					float64(style::ConvertScale(10)));
				const auto bgColor = anim::with_alpha(
					st::windowBgActive->c,
					0.14 + 0.12 * hoverVal + 0.10 * pressVal);
				{
					auto hq = PainterHighQualityEnabler(p);
					p.setPen(Qt::NoPen);
					p.setBrush(bgColor);
					p.drawRoundedRect(pillRect, r, r);
				}
				if (hasRipple()) {
					auto clipPath = QPainterPath();
					clipPath.addRoundedRect(pillRect, r, r);
					p.save();
					auto hq = PainterHighQualityEnabler(p);
					p.setClipPath(
						clipPath,
						p.hasClipping() ? Qt::IntersectClip : Qt::ReplaceClip);
					paintRipple(p, ripplePos, rippleColor);
					p.restore();
				}
			} else if (peerContainer) {
				iconScale = 1.0 + 0.10 * rawHover - 0.08 * rawPress;
				const auto idleBg = anim::with_alpha(*peerContainer, 0.72);
				const auto hoverBg = ancestors.peerHover.value_or(st::windowBgOver->c);
				const auto pressedBg = ancestors.peerPress.value_or(st::windowBgRipple->c);
				const auto hoveredBg = anim::color(idleBg, hoverBg, hoverVal);
				const auto bgColor = (pressVal > 0.)
					? anim::color(hoveredBg, pressedBg, pressVal)
					: hoveredBg;
				const auto r = sizeF / 2.;
				{
					auto hq = PainterHighQualityEnabler(p);
					p.setPen(Qt::NoPen);
					p.setBrush(bgColor);
					p.drawRoundedRect(pillRect, r, r);
				}
				if (hasRipple()) {
					auto clipPath = QPainterPath();
					clipPath.addRoundedRect(pillRect, r, r);
					p.save();
					auto hq = PainterHighQualityEnabler(p);
					p.setClipPath(
						clipPath,
						p.hasClipping() ? Qt::IntersectClip : Qt::ReplaceClip);
					paintRipple(p, ripplePos, rippleColor);
					p.restore();
				}
			} else {
				// Clean M3 Expressive action button: zero idle circle, soft halo + spring icon scale on hover.
				iconScale = 1.0 + 0.14 * rawHover - 0.10 * rawPress;
				if (hoverVal > 0.01 || pressVal > 0.01) {
					const auto hoverBg = anim::with_alpha(
						st::windowBgOver->c,
						0.78 * hoverVal);
					const auto bgColor = (pressVal > 0.)
						? anim::color(hoverBg, st::windowBgRipple->c, pressVal)
						: hoverBg;
					const auto r = sizeF / 2.;
					auto hq = PainterHighQualityEnabler(p);
					p.setPen(Qt::NoPen);
					p.setBrush(bgColor);
					p.drawRoundedRect(pillRect, r, r);
				}
				if (hasRipple()) {
					auto clipPath = QPainterPath();
					clipPath.addRoundedRect(pillRect, sizeF / 2., sizeF / 2.);
					p.save();
					auto hq = PainterHighQualityEnabler(p);
					p.setClipPath(
						clipPath,
						p.hasClipping() ? Qt::IntersectClip : Qt::ReplaceClip);
					paintRipple(p, ripplePos, rippleColor);
					p.restore();
				}
			}
		} else {
			paintRipple(p, _st.rippleAreaPosition, rippleColor);
		}
	} else {
		paintRipple(p, _st.rippleAreaPosition, rippleColor);
	}

	const auto effectiveIconColor = _iconColorOverride
		? _iconColorOverride
		: pinChip
		? std::make_optional(st::windowActiveTextFg->c)
		: peerAccent;
	const auto applyIconXform = (std::abs(iconScale - 1.0) > 0.002)
		|| (std::abs(iconAngle) > 0.05);
	if (applyIconXform) {
		const auto iconRect = myrtlrect(QRect(position, icon->size()));
		const auto cx = iconRect.x() + iconRect.width() / 2.;
		const auto cy = iconRect.y() + iconRect.height() / 2.;
		p.save();
		p.setRenderHint(QPainter::Antialiasing, true);
		p.setRenderHint(QPainter::SmoothPixmapTransform, true);
		p.translate(cx, cy);
		if (std::abs(iconAngle) > 0.05) {
			p.rotate(iconAngle);
		}
		if (std::abs(iconScale - 1.0) > 0.002) {
			p.scale(iconScale, iconScale);
		}
		p.translate(-cx, -cy);
	}
	if (effectiveIconColor) {
		icon->paint(p, position, width(), *effectiveIconColor);
	} else {
		icon->paint(p, position, width());
	}
	if (overIconOpacity > 0. && overIconOpacity < 1.) {
		const auto iconOver = overIcon();
		if (iconOver != icon) {
			p.setOpacity(overIconOpacity);
			if (effectiveIconColor) {
				iconOver->paint(p, position, width(), *effectiveIconColor);
			} else {
				iconOver->paint(p, position, width());
			}
		}
	}
	if (applyIconXform) {
		p.restore();
	}
}

void IconButton::onStateChanged(State was, StateChangeSource source) {
	RippleButton::onStateChanged(was, source);

	auto over = isOver();
	auto wasOver = static_cast<bool>(was & StateFlag::Over);
	if (over != wasOver) {
		if (_st.duration) {
			auto from = over ? 0. : 1.;
			auto to = over ? 1. : 0.;
			_a_over.start([this] { update(); }, from, to, _st.duration);
		} else {
			update();
		}
	}

	const auto wasEnabled = !(was & StateFlag::Disabled);
	const auto nowEnabled = !isDisabled();
	UpdateMorphAnimations(
		_a_morphHover,
		_a_morphPress,
		IsExpressiveIconActionButton(*this, _st.rippleAreaSize),
		over && nowEnabled,
		wasOver && wasEnabled,
		isDown() && nowEnabled,
		static_cast<bool>(was & StateFlag::Down) && wasEnabled,
		[this] { update(); });
}

QPoint IconButton::prepareRippleStartPosition() const {
	if (!property("caelestia_custom_backdrop").toBool()
		&& IsExpressiveIconActionButton(*this, _st.rippleAreaSize)) {
		const auto icon = _iconOverride ? _iconOverride : &_st.icon;
		const auto pinChip = property("caelestia_pin_chip").toBool();
		const auto hasPeerContainer = ResolveAncestorProps(*this)
			.peerContainer.has_value();
		const auto pillRect = ComputeExpressiveIconPillRect(
			*this,
			_st,
			icon,
			pinChip,
			hasPeerContainer).toAlignedRect();
		if (!pillRect.isEmpty()) {
			const auto result = mapFromGlobal(QCursor::pos())
				- pillRect.topLeft();
			const auto rect = QRect(QPoint(), pillRect.size());
			return rect.contains(result)
				? result
				: DisabledRippleStartPosition();
		}
	}
	auto result = mapFromGlobal(QCursor::pos())
		- _st.rippleAreaPosition;
	auto rect = QRect(0, 0, _st.rippleAreaSize, _st.rippleAreaSize);
	return rect.contains(result)
		? result
		: DisabledRippleStartPosition();
}

QImage IconButton::prepareRippleMask() const {
	if (!property("caelestia_custom_backdrop").toBool()
		&& IsExpressiveIconActionButton(*this, _st.rippleAreaSize)) {
		const auto icon = _iconOverride ? _iconOverride : &_st.icon;
		const auto pinChip = property("caelestia_pin_chip").toBool();
		const auto hasPeerContainer = ResolveAncestorProps(*this)
			.peerContainer.has_value();
		const auto pillRect = ComputeExpressiveIconPillRect(
			*this,
			_st,
			icon,
			pinChip,
			hasPeerContainer).toAlignedRect();
		if (!pillRect.isEmpty()) {
			if (pinChip) {
				const auto r = std::min(
					pillRect.width() / 2,
					style::ConvertScale(10));
				return RippleAnimation::RoundRectMask(pillRect.size(), r);
			}
			return RippleAnimation::EllipseMask(pillRect.size());
		}
	}
	return RippleAnimation::EllipseMask(QSize(_st.rippleAreaSize, _st.rippleAreaSize));
}

CrossButton::CrossButton(QWidget *parent, const style::CrossButton &st) : RippleButton(parent, st.ripple)
, _st(st)
, _loadingAnimation([=](crl::time now) { return loadingCallback(now); }) {
	resize(_st.width, _st.height);
	setCursor(style::cur_pointer);
	setVisible(false);
}

bool CrossButton::loadingCallback(crl::time now) {
	const auto result = !stopLoadingAnimation(now);
	if (!result || !anim::Disabled()) {
		update();
	}
	return result;
}

void CrossButton::toggle(bool visible, anim::type animated) {
	if (_shown != visible) {
		_shown = visible;
		if (animated == anim::type::normal) {
			if (isHidden()) {
				setVisible(true);
			}
			const auto expressive = anim::ExpressiveEnabled();
			_showAnimation.start(
				[=] { animationCallback(); },
				_shown ? 0. : 1.,
				_shown ? 1. : 0.,
				expressive
					? std::max<crl::time>(_st.duration, _shown ? 240 : 180)
					: _st.duration,
				expressive
					? anim::transition(_shown
						? anim::expressiveSpatial
						: anim::expressiveEffects)
					: anim::linear);
		}
	}
	if (animated == anim::type::instant) {
		finishAnimating();
	}
}

void CrossButton::animationCallback() {
	update();
	if (!_showAnimation.animating()) {
		setVisible(_shown);
	}
}

void CrossButton::paintEvent(QPaintEvent *e) {
	auto p = QPainter(this);

	auto over = isOver();
	auto down = isDown();
	const auto rawShown = _showAnimation.value(_shown ? 1. : 0.);
	const auto shown = std::clamp(rawShown, 0., 1.);
	p.setOpacity(shown);

	const auto expressive = anim::ExpressiveEnabled();
	const auto morph = expressive ? FindButtonMorph(this) : nullptr;
	const auto hoverVal = expressive
		? std::clamp(
			morph
				? morph->hover.value((over && !isDisabled()) ? 1. : 0.)
				: ((over && !isDisabled()) ? 1. : 0.),
			0.,
			1.)
		: 0.;
	const auto pressVal = expressive
		? std::clamp(
			morph
				? morph->press.value((down && !isDisabled()) ? 1. : 0.)
				: ((down && !isDisabled()) ? 1. : 0.),
			0.,
			1.)
		: 0.;
	const auto haloMix = std::clamp(std::max(hoverVal, pressVal), 0., 1.);
	if (expressive && shown > 0.01 && haloMix > 0.005) {
		const auto haloBase = float64(std::min(width(), height())) - style::ConvertScale(4);
		const auto haloSize = haloBase * (0.84 + 0.16 * haloMix);
		if (haloSize > 4.0) {
			const auto cx = _st.crossPosition.x() + _st.cross.size / 2.0;
			const auto cy = _st.crossPosition.y() + _st.cross.size / 2.0;
			auto hq = PainterHighQualityEnabler(p);
			p.setPen(Qt::NoPen);
			const auto hoverHalo = anim::with_alpha(
				st::windowBgOver->c,
				0.75 * hoverVal);
			p.setBrush(anim::color(
				hoverHalo,
				st::windowBgRipple->c,
				pressVal));
			p.drawEllipse(QPointF(cx, cy), haloSize / 2.0, haloSize / 2.0);
		}
	}

	paintRipple(p, _st.crossPosition);

	auto loading = 0.;
	if (_loadingAnimation.animating()) {
		const auto now = crl::now();
		if (stopLoadingAnimation(now)) {
			_loadingAnimation.stop();
		} else if (anim::Disabled()) {
			CrossAnimation::paintStaticLoading(
				p,
				_st.cross,
				over ? _st.crossFgOver : _st.crossFg,
				_st.crossPosition.x(),
				_st.crossPosition.y(),
				width(),
				shown);
			return;
		} else {
			loading = ((now - _loadingAnimation.started())
				% _st.loadingPeriod) / float64(_st.loadingPeriod);
		}
	}
	CrossAnimation::paint(
		p,
		_st.cross,
		over ? _st.crossFgOver : _st.crossFg,
		_st.crossPosition.x(),
		_st.crossPosition.y(),
		width(),
		shown,
		loading);
}

bool CrossButton::stopLoadingAnimation(crl::time now) {
	if (!_loadingStopMs) {
		return false;
	}
	const auto stopPeriod = (_loadingStopMs - _loadingAnimation.started())
		/ _st.loadingPeriod;
	const auto currentPeriod = (now - _loadingAnimation.started())
		/ _st.loadingPeriod;
	if (currentPeriod != stopPeriod) {
		Assert(currentPeriod > stopPeriod);
		return true;
	}
	return false;
}

void CrossButton::setLoadingAnimation(bool enabled) {
	if (enabled) {
		_loadingStopMs = 0;
		if (!_loadingAnimation.animating()) {
			_loadingAnimation.start();
		}
	} else if (_loadingAnimation.animating()) {
		_loadingStopMs = crl::now();
		if (!((_loadingStopMs - _loadingAnimation.started())
			% _st.loadingPeriod)) {
			_loadingAnimation.stop();
		}
	}
	if (anim::Disabled()) {
		update();
	}
}

void CrossButton::onStateChanged(State was, StateChangeSource source) {
	RippleButton::onStateChanged(was, source);

	if (const auto morph = EnsureButtonMorph(this)) {
		const auto wasEnabled = !(was & StateFlag::Disabled);
		const auto nowEnabled = !isDisabled();
		UpdateMorphAnimations(
			morph->hover,
			morph->press,
			anim::ExpressiveEnabled(),
			isOver() && nowEnabled,
			static_cast<bool>(was & StateFlag::Over) && wasEnabled,
			isDown() && nowEnabled,
			static_cast<bool>(was & StateFlag::Down) && wasEnabled,
			[this] { update(); });
	}

	auto over = isOver();
	auto wasOver = static_cast<bool>(was & StateFlag::Over);
	if (over != wasOver) {
		update();
	}
}

QPoint CrossButton::prepareRippleStartPosition() const {
	return mapFromGlobal(QCursor::pos()) - _st.crossPosition;
}

QImage CrossButton::prepareRippleMask() const {
	return RippleAnimation::EllipseMask(QSize(_st.cross.size, _st.cross.size));
}

SettingsButton::SettingsButton(
	QWidget *parent,
	rpl::producer<QString> &&text,
	const style::SettingsButton &st)
: SettingsButton(parent, std::move(text) | rpl::map([=](QString &&text) {
	return TextWithEntities{ std::move(text) };
}), st) {
}

SettingsButton::SettingsButton(
	QWidget *parent,
	rpl::producer<TextWithEntities> &&text,
	const style::SettingsButton &st,
	const Text::MarkedContext &context)
: RippleButton(parent, st.ripple)
, _st(st)
, _padding(_st.padding)
, _context(context) {
	std::move(
		text
	) | rpl::on_next([this](TextWithEntities &&value) {
		setText(std::move(value));
	}, lifetime());
}

SettingsButton::SettingsButton(
	QWidget *parent,
	std::nullptr_t,
	const style::SettingsButton &st)
: RippleButton(parent, st.ripple)
, _st(st)
, _padding(_st.padding) {
}

SettingsButton::~SettingsButton() = default;

void SettingsButton::finishAnimating() {
	if (_toggle) {
		_toggle->finishAnimating();
	}
	_a_morphHover.stop();
	_a_morphPress.stop();
	Ui::RippleButton::finishAnimating();
}

SettingsButton *SettingsButton::toggleOn(
		rpl::producer<bool> &&toggled,
		bool ignoreClick) {
	Expects(_toggle == nullptr);

	_toggle = std::make_unique<Ui::ToggleView>(
		isOver() ? _st.toggleOver : _st.toggle,
		false,
		[this] { rtlupdate(toggleRect()); });
	if (!ignoreClick) {
		addClickHandler([this] {
			_toggle->setChecked(!_toggle->checked(), anim::type::normal);
		});
	}
	std::move(
		toggled
	) | rpl::on_next([this](bool toggled) {
		_toggle->setChecked(toggled, anim::type::normal);
	}, lifetime());
	_toggle->checkedChanges() | rpl::on_next([this] {
		accessibilityStateChanged({ .checked = true });
	}, lifetime());
	_toggle->finishAnimating();
	if (_allowTextLines != 1) {
		resizeToWidth(widthNoMargins());
	}
	return this;
}

bool SettingsButton::toggled() const {
	return _toggle ? _toggle->checked() : false;
}

AccessibilityState SettingsButton::accessibilityState() const {
	if (!_toggle) {
		return {};
	}
	return { .checkable = true, .checked = _toggle->checked() };
}

void SettingsButton::setToggleLocked(bool locked) {
	if (_toggle) {
		_toggle->setLocked(locked);
	}
}

rpl::producer<bool> SettingsButton::toggledChanges() const {
	if (_toggle) {
		return _toggle->checkedChanges();
	}
	return nullptr;
}

rpl::producer<bool> SettingsButton::toggledValue() const {
	if (_toggle) {
		return _toggle->checkedValue();
	}
	return nullptr;
}

void SettingsButton::setColorOverride(
		std::optional<QColor> textColorOverride) {
	_textColorOverride = textColorOverride;
	update();
}

void SettingsButton::setPaddingOverride(style::margins padding) {
	_padding = padding;
	resizeToWidth(widthNoMargins());
}

void SettingsButton::setAllowTextLines(int lines) {
	const auto wrapChanged = ((_allowTextLines == 1) != (lines == 1));
	_allowTextLines = lines;
	if (wrapChanged) {
		// An export of _text would lose colorized parts and custom objects.
		auto source = _textSource;
		setText(std::move(source));
	}
	resizeToWidth(widthNoMargins());
	update();
}

const style::SettingsButton &SettingsButton::st() const {
	return _st;
}

int SettingsButton::fullTextWidth() const {
	return _text.maxWidth();
}

QPainterPath SettingsButton::expressivePlaquePath() const {
	if (ShouldPaintExpressiveRowPill(*this)) {
		const auto effectiveOver = isOver() && !isDisabled();
		const auto hoverVal = std::clamp(
			_a_morphHover.value(effectiveOver ? 1. : 0.),
			-0.15,
			1.15);
		const auto pressVal = std::clamp(
			_a_morphPress.value((isDown() && !isDisabled()) ? 1. : 0.),
			-0.15,
			1.15);
		return ExpressiveRowPlaquePath(*this, hoverVal, pressVal);
	}
	if (const auto splitOwner = FindSplitToggleOwner(*this)) {
		return ExpressiveSplitTogglePlaquePath(*this, *splitOwner);
	}
	return {};
}

void SettingsButton::paintEvent(QPaintEvent *e) {
	auto p = QPainter(this);

	const auto paintOver = (isOver() || isDown()) && !isDisabled();
	paintBg(p, e->rect(), paintOver);

	if (hasRipple()) {
		if (ShouldPaintExpressiveRowPill(*this)) {
			const auto hoverVal = std::clamp(
				_a_morphHover.value((isOver() && !isDisabled()) ? 1. : 0.),
				-0.15,
				1.15);
			const auto pressVal = std::clamp(
				_a_morphPress.value((isDown() && !isDisabled()) ? 1. : 0.),
				-0.15,
				1.15);
			const auto clipPath = ExpressiveRowPlaquePath(*this, hoverVal, pressVal);
			if (!clipPath.isEmpty()) {
				p.save();
				auto hq = PainterHighQualityEnabler(p);
				p.setClipPath(
					clipPath,
					p.hasClipping() ? Qt::IntersectClip : Qt::ReplaceClip);
				paintRipple(p, 0, 0);
				p.restore();
			}
		} else if (const auto splitOwner = FindSplitToggleOwner(*this)) {
			const auto clipPath = ExpressiveSplitTogglePlaquePath(*this, *splitOwner);
			if (!clipPath.isEmpty()) {
				p.save();
				auto hq = PainterHighQualityEnabler(p);
				p.setClipPath(
					clipPath,
					p.hasClipping() ? Qt::IntersectClip : Qt::ReplaceClip);
				paintRipple(p, 0, 0);
				p.restore();
			}
		} else {
			paintRipple(p, 0, 0);
		}
	}

	const auto outerw = width();
	paintText(p, paintOver, outerw);

	if (_toggle) {
		paintToggle(p, outerw);
	}
}

void SettingsButton::paintBg(
		QPainter &p,
		const QRect &rect,
		bool over) const {
	const auto splitOwner = ShouldPaintExpressiveRowPill(*this)
		? nullptr
		: FindSplitToggleOwner(*this);
	if (!ShouldPaintExpressiveRowPill(*this) && !splitOwner) {
		p.fillRect(rect, over ? _st.textBgOver : _st.textBg);
		return;
	}
	const auto ancestors = ResolveAncestorProps(*this);
	const auto outerBg = ancestors.peerBg.value_or(st::boxBg->c);
	p.fillRect(rect, outerBg);
	const auto effectiveOver = (isOver() && !isDisabled())
		|| (over && !isDown() && !isDisabled());
	const auto rawHover = _a_morphHover.value(effectiveOver ? 1. : 0.);
	const auto rawPress = _a_morphPress.value(
		(isDown() && !isDisabled()) ? 1. : 0.);
	const auto hoverVal = std::clamp(rawHover, 0., 1.);
	const auto pressVal = std::clamp(rawPress, 0., 1.);
	const auto plaquePath = splitOwner
		? ExpressiveSplitTogglePlaquePath(*this, *splitOwner)
		: ExpressiveRowPlaquePath(
			*this,
			std::clamp(rawHover, -0.15, 1.15),
			std::clamp(rawPress, -0.15, 1.15));
	if (!plaquePath.isEmpty()) {
		auto hq = PainterHighQualityEnabler(p);
		p.setPen(Qt::NoPen);
		const auto restColor = ancestors.peerCard.value_or(anim::color(
			st::boxBg->c,
			st::windowBgOver->c,
			0.72));
		const auto hoverColor = ancestors.peerHover.value_or(anim::color(
			st::windowBgOver->c,
			st::windowBgRipple->c,
			0.75));
		const auto pressColor = ancestors.peerPress.value_or(st::windowBgRipple->c);
		const auto hoveredColor = anim::color(restColor, hoverColor, hoverVal);
		p.setBrush((pressVal > 0.)
			? anim::color(hoveredColor, pressColor, pressVal)
			: hoveredColor);
		p.drawPath(plaquePath);
	}
}

void SettingsButton::paintText(QPainter &p, bool over, int outerw) const {
	const auto available = textAvailableWidth(outerw);
	if (available <= 0) {
		return;
	}
	p.setPen(_textColorOverride
		? QPen(*_textColorOverride)
		: over
		? _st.textFgOver
		: _st.textFg);
	_text.drawLeftElided(
		p,
		_padding.left(),
		_padding.top(),
		available,
		outerw,
		_allowTextLines);
}

int SettingsButton::textAvailableWidth(int outerw) const {
	return outerw
		- _padding.left()
		- _padding.right()
		- (_toggle ? (_st.toggleSkip + _toggle->getSize().width()) : 0);
}

void SettingsButton::paintToggle(QPainter &p, int outerw) const {
	if (_toggle) {
		auto rect = toggleRect();
		_toggle->paint(p, rect.left(), rect.top(), outerw);
	}
}

QRect SettingsButton::toggleRect() const {
	Expects(_toggle != nullptr);

	auto size = _toggle->getSize();
	auto left = width() - _st.toggleSkip - size.width();
	auto top = (height() - size.height()) / 2;
	return { QPoint(left, top), size };
}

QRect SettingsButton::maybeToggleRect() const {
	return _toggle ? toggleRect() : QRect(0, 0, 0, 0);
}

int SettingsButton::resizeGetHeight(int newWidth) {
	const auto single = _padding.top() + _st.height + _padding.bottom();
	const auto available = textAvailableWidth(newWidth);
	if (_allowTextLines == 1 || available <= 0 || _text.isEmpty()) {
		return single;
	}
	const auto height = _text.countDimensions(Text::SimpleGeometry(
		available,
		_allowTextLines,
		0,
		false)).height;
	return std::max(single, single - _text.lineHeight() + height);
}

void SettingsButton::onStateChanged(
		State was,
		StateChangeSource source) {
	const auto wasDisabled = !!(was & StateFlag::Disabled);
	const auto nowDisabled = isDisabled();
	if (!nowDisabled || !isDown()) {
		RippleButton::onStateChanged(was, source);
	}
	if (_toggle) {
		_toggle->setStyle(isOver() ? _st.toggleOver : _st.toggle);
	}
	if (nowDisabled != wasDisabled) {
		setPointerCursor(!isDisabled());
	}
	const auto wasEnabled = !wasDisabled;
	const auto nowEnabled = !nowDisabled;
	UpdateMorphAnimations(
		_a_morphHover,
		_a_morphPress,
		ShouldPaintExpressiveRowPill(*this)
			|| (FindSplitToggleOwner(*this) != nullptr),
		isOver() && nowEnabled,
		static_cast<bool>(was & StateFlag::Over) && wasEnabled,
		isDown() && nowEnabled,
		static_cast<bool>(was & StateFlag::Down) && wasEnabled,
		[this] { update(); });
}

void SettingsButton::setText(TextWithEntities &&text) {
	const auto minResizeWidth = (_allowTextLines == 1) ? kQFixedMax : 1;
	if (_text.minResizeWidth() != minResizeWidth) {
		_text = Text::String(minResizeWidth);
	}
	_textSource = std::move(text);
	_text.setMarkedText(_st.style, _textSource, kMarkupTextOptions, _context);
	accessibilityNameChanged();
	if (_allowTextLines != 1) {
		resizeToWidth(widthNoMargins());
	}
	update();
}

void InvalidateButtonAncestorCache() {
	++sAncestorCacheGen;
}

not_null<RippleButton*> CreateSimpleRectButton(
		QWidget *parent,
		const style::RippleAnimation &st) {
	const auto result = CreateChild<SimpleRippleButton>(parent, st);
	result->paintRequest() | rpl::on_next([result] {
		auto p = QPainter(result);
		result->paintRipple(p, 0, 0);
	}, result->lifetime());
	return result;
}

not_null<RippleButton*> CreateSimpleSettingsButton(
		QWidget *parent,
		const style::RippleAnimation &st,
		const style::color &bg) {
	const auto result = CreateChild<SimpleRippleButton>(parent, st);
	result->paintRequest() | rpl::on_next([result, bg] {
		auto p = QPainter(result);
		const auto paintOver = (result->isOver() || result->isDown())
			&& !result->isDisabled();
		if (paintOver) {
			p.fillRect(result->rect(), bg);
		}
		result->paintRipple(p, 0, 0);
	}, result->lifetime());
	return result;
}

not_null<RippleButton*> CreateSimpleCircleButton(
		QWidget *parent,
		const style::RippleAnimation &st) {
	const auto result = CreateChild<SimpleCircleButton>(parent, st);
	result->paintRequest() | rpl::on_next([result] {
		auto p = QPainter(result);
		result->paintRipple(p, 0, 0);
	}, result->lifetime());
	return result;
}

not_null<RippleButton*> CreateSimpleRoundButton(
		QWidget *parent,
		const style::RippleAnimation &st) {
	const auto result = CreateChild<SimpleRoundButton>(parent, st);
	result->paintRequest() | rpl::on_next([result] {
		auto p = QPainter(result);
		result->paintRipple(p, 0, 0);
	}, result->lifetime());
	return result;
}

} // namespace Ui
