// This file is part of Desktop App Toolkit,
// a set of libraries for developing nice desktop applications.
//
// For license and copyright information please follow this link:
// https://github.com/desktop-app/legal/blob/master/LEGAL
//
#include "ui/widgets/menu/menu_action.h"

#include "base/flat_map.h"
#include "base/invoke_queued.h"
#include "ui/effects/animation_value.h"
#include "ui/effects/ripple_animation.h"
#include "ui/painter.h"
#include "styles/palette.h"

#include <QAction>
#include <QtGui/QPainterPath>
#include <QtGui/QtEvents>

#include <algorithm>
#include <cmath>

namespace Ui::Menu {
namespace {

constexpr auto kActionMorphDuration = crl::time(300);

struct ActionPressState {
	Ui::Animations::Simple anim;
	bool down = false;
};

base::flat_map<const Action*, ActionPressState*> sActionPressStates;

[[nodiscard]] QMargins ActionPillMargins() {
	const auto insetX = style::ConvertScale(6);
	const auto insetY = style::ConvertScale(1);
	return QMargins(insetX, insetY, insetX, insetY);
}

[[nodiscard]] QRect ActionPillRect(int width, int height) {
	return QRect(0, 0, width, height).marginsRemoved(ActionPillMargins());
}

[[nodiscard]] float64 ActionPillRadius(const QRect &pillRect) {
	return std::min(
		float64(style::ConvertScale(10)),
		std::min(pillRect.width(), pillRect.height()) / 2.);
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

[[nodiscard]] QPainterPath ActionPlaquePath(
		const QWidget &widget,
		int height,
		float64 hoverVal) {
	const auto pillRect = ActionPillRect(widget.width(), height);
	if (pillRect.isEmpty()) {
		return {};
	}
	auto prevAdjacent = false;
	auto nextAdjacent = false;
	if (const auto parent = widget.parentWidget()) {
		for (const auto child : parent->children()) {
			const auto sibling = dynamic_cast<const ItemBase*>(child);
			if (!sibling
				|| sibling == &widget
				|| sibling->isHidden()
				|| sibling->height() <= 0
				|| sibling->isSeparator()) {
				continue;
			}
			if (std::abs(sibling->x() - widget.x()) <= 8
				&& std::abs(sibling->width() - widget.width()) <= 8) {
				if (std::abs(sibling->y() + sibling->height() - widget.y()) <= 2) {
					prevAdjacent = true;
				}
				if (std::abs(widget.y() + height - sibling->y()) <= 2) {
					nextAdjacent = true;
				}
			}
		}
	}
	const auto outerR = float64(style::ConvertScale(14));
	const auto innerR = float64(style::ConvertScale(4));
	const auto baseTop = prevAdjacent ? innerR : outerR;
	const auto baseBottom = nextAdjacent ? innerR : outerR;
	const auto topRadius = baseTop + (outerR - baseTop) * hoverVal;
	const auto bottomRadius = baseBottom + (outerR - baseBottom) * hoverVal;
	return ConnectedRoundedRectPath(QRectF(pillRect), topRadius, bottomRadius);
}

[[nodiscard]] TextWithEntities ParseMenuItem(const QString &text) {
	auto result = TextWithEntities();
	result.text.reserve(text.size());
	auto afterAmpersand = false;
	for (const auto &ch : text) {
		if (afterAmpersand) {
			afterAmpersand = false;
			if (ch == '&') {
				result.text.append(ch);
			} else {
				result.entities.append(EntityInText{
					EntityType::Underline,
					int(result.text.size()),
					1 });
				result.text.append(ch);
			}
		} else if (ch == '&') {
			afterAmpersand = true;
		} else {
			result.text.append(ch);
		}
	}
	return result;
}

TextParseOptions MenuTextOptions = {
	TextParseLinks | TextParseMarkdown, // flags
	0, // maxw
	0, // maxh
	Qt::LayoutDirectionAuto, // dir
};

} // namespace

Action::Action(
	not_null<Menu*> parent,
	const style::Menu &st,
	const QString &text,
	Fn<void()> callback,
	const style::icon *icon,
	const style::icon *iconOver)
: ItemBase(parent, st)
, _queuedCallback(callback
	? std::make_shared<Fn<void()>>(std::move(callback))
	: nullptr)
, _st(st)
, _icon(icon)
, _iconOver(iconOver)
, _height(_st.itemPadding.top()
	+ _st.itemStyle.font->height
	+ _st.itemPadding.bottom()) {
	setAcceptBoth(true);

	fitToMenuWidth();
	setText(text);
	setPointerCursor(isEnabled());

	enableMouseSelecting();
	const auto pressState = lifetime().make_state<ActionPressState>();
	sActionPressStates.insert_or_assign(this, pressState);
	lifetime().add([this] {
		sActionPressStates.erase(this);
	});
	events(
	) | rpl::on_next([=](not_null<QEvent*> e) {
		const auto nextDown = (e->type() == QEvent::MouseButtonPress)
			? true
			: (e->type() == QEvent::MouseButtonRelease
				|| e->type() == QEvent::Leave)
			? false
			: pressState->down;
		if (nextDown != pressState->down) {
			pressState->down = nextDown;
			if (anim::ExpressiveEnabled() && !anim::Disabled()) {
				pressState->anim.start(
					[this] { update(); },
					nextDown ? 0. : 1.,
					nextDown ? 1. : 0.,
					220,
					anim::transition(anim::expressiveSpatial));
			} else {
				pressState->anim.stop();
				update();
			}
		}
	}, lifetime());

	selects(
	) | rpl::on_next([=](const CallbackData &data) {
		if (anim::ExpressiveEnabled()) {
			_a_morphHover.start(
				[this] { update(); },
				data.selected ? 0. : 1.,
				data.selected ? 1. : 0.,
				kActionMorphDuration,
				anim::transition(anim::expressiveSpatial));
		} else {
			_a_morphHover.stop();
		}
	}, lifetime());
}

void Action::finishAnimating() {
	if (const auto it = sActionPressStates.find(this);
		it != end(sActionPressStates)) {
		it->second->anim.stop();
	}
	_a_morphHover.stop();
	ItemBase::finishAnimating();
}

void Action::invokeHandler() {
	if (_queuedCallback) {
		InvokeQueued(this, [callback = _queuedCallback] { (*callback)(); });
	}
	ItemBase::invokeHandler();
}

void Action::setHasSubmenu(bool value) {
	if (hasSubmenu() != value) {
		ItemBase::setHasSubmenu(value);
		updateTextWidth();
	}
}

void Action::paintEvent(QPaintEvent *e) {
	auto p = QPainter(this);
	paint(p);
}

void Action::paintBackground(QPainter &p, bool selected) {
	if (anim::ExpressiveEnabled()) {
		p.fillRect(0, 0, width(), _height, _st.itemBg);
		const auto pressIt = sActionPressStates.find(this);
		const auto pressVal = (pressIt != end(sActionPressStates))
			? std::clamp(pressIt->second->anim.value(isDown() ? 1. : 0.), 0., 1.)
			: (isDown() ? 1. : 0.);
		const auto parent = parentWidget();
		const auto glideRectVar = parent
			? parent->property("caelestia_menu_hover_rect")
			: QVariant();
		const auto glideAlphaVar = parent
			? parent->property("caelestia_menu_hover_alpha")
			: QVariant();
		if (glideRectVar.isValid() && glideAlphaVar.isValid()) {
			const auto alpha = std::clamp(glideAlphaVar.toDouble(), 0., 1.);
			const auto menuPill = glideRectVar.toRectF().translated(-x(), -y());
			const auto bounds = QRectF(0, 0, width(), _height);
			if (alpha > 0.005
				&& !menuPill.isEmpty()
				&& menuPill.intersects(bounds)) {
				auto hq = PainterHighQualityEnabler(p);
				p.save();
				p.setClipRect(
					bounds,
					p.hasClipping() ? Qt::IntersectClip : Qt::ReplaceClip);
				const auto maxR = std::min(menuPill.width(), menuPill.height()) / 2.;
				const auto targetR = float64(style::ConvertScale(12))
					- float64(style::ConvertScale(3)) * pressVal;
				const auto radius = std::max(0., std::min(targetR, maxR));
				auto fill = anim::color(
					_st.itemBgOver->c,
					_st.ripple.color->c,
					0.35 * pressVal);
				fill.setAlphaF(fill.alphaF() * alpha);
				p.setPen(Qt::NoPen);
				p.setBrush(fill);
				p.drawRoundedRect(menuPill, radius, radius);
				p.restore();
			}
			return;
		}
		const auto hoverVal = std::clamp(
			_a_morphHover.value(selected ? 1. : 0.),
			0.,
			1.);
		if (hoverVal > 0.001) {
			const auto insetX = style::ConvertScale(6);
			const auto insetY = style::ConvertScale(2);
			const auto pillRect = QRect(
				insetX,
				insetY,
				width() - 2 * insetX,
				_height - 2 * insetY);
			if (!pillRect.isEmpty()) {
				auto hq = PainterHighQualityEnabler(p);
				const auto maxR = std::min(pillRect.width(), pillRect.height()) / 2.;
				const auto targetR = float64(style::ConvertScale(12))
					- float64(style::ConvertScale(3)) * pressVal;
				const auto radius = std::max(0., std::min(targetR, maxR));
				auto fill = anim::color(
					_st.itemBgOver->c,
					_st.ripple.color->c,
					0.35 * pressVal);
				fill.setAlphaF(fill.alphaF() * hoverVal);
				p.setPen(Qt::NoPen);
				p.setBrush(fill);
				p.drawRoundedRect(QRectF(pillRect), radius, radius);
			}
		}
		return;
	}
	p.fillRect(0, 0, width(), _height, _st.itemBg);
	if (selected) {
		const auto pillRect = ActionPillRect(width(), _height);
		if (!pillRect.isEmpty()) {
			auto hq = PainterHighQualityEnabler(p);
			const auto radius = ActionPillRadius(pillRect);
			p.setPen(Qt::NoPen);
			p.setBrush(_st.itemBgOver);
			p.drawRoundedRect(pillRect, radius, radius);
		}
	}
}

void Action::paintText(QPainter &p) {
	_text.drawLeftElided(
		p,
		_st.itemPadding.left(),
		_st.itemPadding.top(),
		_textWidth,
		width());
}

void Action::paint(QPainter &p) {
	const auto enabled = isEnabled();
	const auto selected = isSelected();
	paintBackground(p, selected);
	if (enabled && hasRipple()) {
		const auto margins = ActionPillMargins();
		auto clipPath = QPainterPath();
		if (anim::ExpressiveEnabled()) {
			const auto hoverVal = std::clamp(
				_a_morphHover.value(selected ? 1. : 0.),
				0.,
				1.);
			clipPath = ActionPlaquePath(*this, _height, hoverVal);
		} else {
			const auto pillRect = ActionPillRect(width(), _height);
			if (!pillRect.isEmpty()) {
				const auto radius = ActionPillRadius(pillRect);
				clipPath.addRoundedRect(pillRect, radius, radius);
			}
		}
		if (!clipPath.isEmpty()) {
			p.save();
			auto hq = PainterHighQualityEnabler(p);
			p.setClipPath(
				clipPath,
				p.hasClipping() ? Qt::IntersectClip : Qt::ReplaceClip);
			RippleButton::paintRipple(p, margins.left(), margins.top());
			p.restore();
		}
	}
	if (const auto icon = (selected ? _iconOver : _icon)) {
		icon->paint(p, _st.itemIconPosition, width());
	}
	p.setPen(selected ? _st.itemFgOver : (enabled ? _st.itemFg : _st.itemFgDisabled));
	paintText(p);
	if (hasSubmenu()) {
		const auto skip = _st.itemRightSkip;
		const auto left = width() - skip - _st.arrow.width();
		const auto top = (_height - _st.arrow.height()) / 2;
		if (enabled) {
			_st.arrow.paint(p, left, top, width());
		} else {
			_st.arrow.paint(
				p,
				left,
				top,
				width(),
				_st.itemFgDisabled->c);
		}
	} else if (!_shortcut.isEmpty()) {
		p.setPen(selected
			? _st.itemFgShortcutOver
			: (enabled ? _st.itemFgShortcut : _st.itemFgShortcutDisabled));
		Ui::DrawTextRight(
			p,
			_st.itemPadding.right(),
			_st.itemPadding.top(),
			width(),
			_shortcut);
	}
}

void Action::setText(const QString &value) {
	if (value == text()) {
		return;
	}
	ItemBase::setText(value);
	const auto actionTextParts = value.split('\t');
	const auto actionText = actionTextParts.empty()
		? QString()
		: actionTextParts[0];
	const auto actionShortcut = (actionTextParts.size() > 1)
		? actionTextParts[1]
		: QString();
	setMarkedText(ParseMenuItem(actionText), actionShortcut);
}

void Action::setMarkedText(
		TextWithEntities text,
		QString shortcut,
		const Text::MarkedContext &context) {
	_text.setMarkedText(_st.itemStyle, text, MenuTextOptions, context);
	_shortcut = std::move(shortcut);
	updateTextWidth();
}

void Action::updateTextWidth() {
	const auto textWidth = _text.maxWidth();
	const auto &padding = _st.itemPadding;

	const auto additionalWidth = hasSubmenu()
		? (_st.itemRightSkip + _st.arrow.width())
		: (!_shortcut.isEmpty())
		? (_st.itemRightSkip + _st.itemStyle.font->width(_shortcut))
		: 0;
	const auto goodWidth = padding.left()
		+ textWidth
		+ additionalWidth
		+ padding.right();

	const auto w = std::clamp(goodWidth, _st.widthMin, _st.widthMax);
	_textWidth = w - (goodWidth - textWidth);
	setMinWidth(w);
	update();
}

const style::Menu &Action::st() const {
	return _st;
}

void Action::changeEvent(QEvent *e) {
	ItemBase::changeEvent(e);
	if (e->type() == QEvent::EnabledChange) {
		setPointerCursor(isEnabled());
		update();
	}
}

QPoint Action::prepareRippleStartPosition() const {
	const auto margins = ActionPillMargins();
	return mapFromGlobal(QCursor::pos())
		- QPoint(margins.left(), margins.top());
}

QImage Action::prepareRippleMask() const {
	const auto pillRect = ActionPillRect(width(), _height);
	const auto pillSize = QSize(
		std::max(1, pillRect.width()),
		std::max(1, pillRect.height()));
	if (anim::ExpressiveEnabled()) {
		return Ui::RippleAnimation::RectMask(pillSize);
	}
	const auto radius = std::min(
		style::ConvertScale(10),
		std::min(pillSize.width(), pillSize.height()) / 2);
	return Ui::RippleAnimation::RoundRectMask(pillSize, std::max(0, radius));
}

int Action::contentHeight() const {
	return _height;
}

void Action::handleKeyPress(not_null<QKeyEvent*> e) {
	if (!isSelected()) {
		return;
	}
	const auto key = e->key();
	if (key == Qt::Key_Enter
		|| key == Qt::Key_Return
		|| key == Qt::Key_Space) {
		setClicked(TriggeredSource::Keyboard);
		return;
	}
}

void Action::setIcon(
		const style::icon *icon,
		const style::icon *iconOver) {
	_icon = icon;
	_iconOver = iconOver ? iconOver : icon;
	update();
}

ImportedAction::ImportedAction(
	not_null<Menu*> parent,
	const style::Menu &st,
	not_null<QAction*> action)
: Action(parent, st, action->text(), nullptr, nullptr, nullptr)
, _action(action) {
	const auto sync = [=] {
		setText(action->text());
		setEnabled(action->isEnabled());
		setCheckable(action->isCheckable());
		setChecked(action->isChecked());
	};
	sync();
	connect(action, &QAction::changed, this, sync);
	connect(action, &QAction::triggered, this, [=] { invokeHandler(); });
}

void ImportedAction::trigger() {
	if (isEnabled()) {
		_action->trigger();
	}
}

} // namespace Ui::Menu
