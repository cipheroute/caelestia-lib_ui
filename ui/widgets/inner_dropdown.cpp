// This file is part of Desktop App Toolkit,
// a set of libraries for developing nice desktop applications.
//
// For license and copyright information please follow this link:
// https://github.com/desktop-app/legal/blob/master/LEGAL
//
#include "ui/widgets/inner_dropdown.h"

#include "base/flat_map.h"
#include "ui/widgets/scroll_area.h"
#include "ui/widgets/shadow.h"
#include "ui/effects/animation_value.h"
#include "ui/effects/panel_animation.h"
#include "ui/image/image_prepare.h"
#include "ui/painter.h"
#include "ui/qt_object_factory.h"
#include "ui/ui_utility.h"
#include "styles/palette.h"

#include <QtGui/QPainterPath>
#include <QtGui/QRegion>

#include <algorithm>
#include <cmath>

namespace Ui {
namespace {

[[nodiscard]] int ExpressiveVerticalPadding() {
	return style::ConvertScale(6);
}

[[nodiscard]] QMargins EffectiveScrollMargin(const style::InnerDropdown &st) {
	auto result = st.scrollMargin;
	if (anim::ExpressiveEnabled()) {
		const auto pad = ExpressiveVerticalPadding();
		result.setTop(std::max(result.top(), pad));
		result.setBottom(std::max(result.bottom(), pad));
	}
	return result;
}

[[nodiscard]] QMargins EffectiveScrollPadding(const style::InnerDropdown &st) {
	auto result = st.scrollPadding;
	if (anim::ExpressiveEnabled()) {
		const auto pad = ExpressiveVerticalPadding();
		const auto addedTop = std::max(0, pad - st.scrollMargin.top());
		const auto addedBottom = std::max(0, pad - st.scrollMargin.bottom());
		result.setTop(std::max(0, result.top() - addedTop));
		result.setBottom(std::max(0, result.bottom() - addedBottom));
	}
	return result;
}

[[nodiscard]] float64 InnerDropdownRadius(const QRect &inner) {
	return std::min(
		float64(style::ConvertScale(20)),
		std::min(inner.width(), inner.height()) / 2.);
}

base::flat_map<const InnerDropdown*, QPixmap> sInnerDropdownShowCaches;

[[nodiscard]] QPointF OriginAnchor(
		const QRect &inner,
		PanelAnimation::Origin origin) {
	switch (origin) {
	case PanelAnimation::Origin::TopLeft:
		return QPointF(inner.left(), inner.top());
	case PanelAnimation::Origin::TopRight:
		return QPointF(inner.left() + inner.width(), inner.top());
	case PanelAnimation::Origin::BottomLeft:
		return QPointF(inner.left(), inner.top() + inner.height());
	case PanelAnimation::Origin::BottomRight:
		return QPointF(
			inner.left() + inner.width(),
			inner.top() + inner.height());
	}
	return QPointF(inner.center());
}

} // namespace

InnerDropdown::InnerDropdown(
	QWidget *parent,
	const style::InnerDropdown &st)
: RpWidget(parent)
, _st(st)
, _roundRect(st::innerDropdownRadius, _st.bg)
, _boxShadow(_st.animation.shadow)
, _hideTimer([=] { hideAnimated(); })
, _scroll(this, _st.scroll) {
	_scroll->scrolls(
	) | rpl::on_next([=] {
		scrolled();
	}, lifetime());

	const auto overlay = Ui::CreateChild<RpWidget>(this);
	overlay->setAttribute(Qt::WA_TransparentForMouseEvents);
	overlay->setAttribute(Qt::WA_NoSystemBackground);
	sizeValue(
	) | rpl::on_next([=](QSize size) {
		overlay->setGeometry(QRect(QPoint(), size));
		overlay->raise();
	}, overlay->lifetime());
	overlay->paintRequest(
	) | rpl::on_next([=](QRect clip) {
		Q_UNUSED(clip);
	}, overlay->lifetime());

	hide();

	lifetime().add([this] {
		sInnerDropdownShowCaches.erase(this);
	});

	shownValue(
	) | rpl::filter([](bool shown) {
		return shown;
	}) | rpl::take(1) | rpl::map([=] {
		// We can't invoke this before the window is created.
		// So instead we start handling them on the first show().
		return macWindowDeactivateEvents();
	}) | rpl::flatten_latest(
	) | rpl::filter([=] {
		return !isHidden();
	}) | rpl::on_next([=] {
		leaveEvent(nullptr);
	}, lifetime());
}

QPointer<RpWidget> InnerDropdown::doSetOwnedWidget(
		object_ptr<RpWidget> widget) {
	auto result = QPointer<RpWidget>(widget);
	widget->heightValue(
	) | rpl::skip(1) | rpl::on_next([=] {
		resizeToContent();
	}, widget->lifetime());
	auto container = _scroll->setOwnedWidget(
		object_ptr<Container>(
			_scroll,
			std::move(widget),
			_st));
	container->resizeToWidth(_scroll->width());
	container->moveToLeft(0, 0);
	container->show();
	result->show();
	return result;
}

void InnerDropdown::setMaxHeight(int newMaxHeight) {
	_maxHeight = newMaxHeight;
	resizeToContent();
}

void InnerDropdown::resizeToContent() {
	const auto scrollMargin = EffectiveScrollMargin(_st);
	auto newWidth = _st.padding.left() + scrollMargin.left() + scrollMargin.right() + _st.padding.right();
	auto newHeight = _st.padding.top() + scrollMargin.top() + scrollMargin.bottom() + _st.padding.bottom();
	if (auto widget = static_cast<Container*>(_scroll->widget())) {
		widget->resizeToContent();
		newWidth += widget->width();
		newHeight += widget->height();
	}
	if (_maxHeight > 0) {
		accumulate_min(newHeight, _maxHeight);
	}
	if (newWidth != width() || newHeight != height()) {
		resize(newWidth, newHeight);
		update();
		finishAnimating();
	}
}

void InnerDropdown::resizeEvent(QResizeEvent *e) {
	const auto inner = rect().marginsRemoved(_st.padding);
	const auto scrollRect = inner.marginsRemoved(EffectiveScrollMargin(_st));
	_scroll->setGeometry(scrollRect);
	if (anim::ExpressiveEnabled()
		&& inner.width() > 2
		&& inner.height() > 2
		&& !scrollRect.isEmpty()) {
		const auto localInner = inner.translated(-scrollRect.topLeft());
		const auto radius = InnerDropdownRadius(inner);
		constexpr auto kMaskInset = 1.;
		auto path = QPainterPath();
		path.addRoundedRect(
			QRectF(localInner).adjusted(
				kMaskInset,
				kMaskInset,
				-kMaskInset,
				-kMaskInset),
			std::max(0., radius - kMaskInset),
			std::max(0., radius - kMaskInset));
		_scroll->setMask(QRegion(path.toFillPolygon().toPolygon()));
	} else {
		_scroll->clearMask();
	}
	if (auto widget = static_cast<RpWidget*>(_scroll->widget())) {
		widget->resizeToWidth(_scroll->width());
		scrolled();
	}
}

void InnerDropdown::scrolled() {
	if (auto widget = static_cast<RpWidget*>(_scroll->widget())) {
		int visibleTop = _scroll->scrollTop();
		int visibleBottom = visibleTop + _scroll->height();
		widget->setVisibleTopBottom(visibleTop, visibleBottom);
	}
}

void InnerDropdown::paintEvent(QPaintEvent *e) {
	QPainter p(this);
	const auto inner = rect().marginsRemoved(_st.padding);

	if (_a_show.animating()) {
		if (auto opacity = _a_opacity.value(_hiding ? 0. : 1.)) {
			const auto it = anim::ExpressiveEnabled()
				? sInnerDropdownShowCaches.find(this)
				: end(sInnerDropdownShowCaches);
			if (it != end(sInnerDropdownShowCaches) && !it->second.isNull()) {
				const auto progress = _a_show.value(1.);
				const auto fadeT = std::clamp(progress / 0.55, 0., 1.);
				const auto scaleX = 0.88 + 0.12 * progress;
				const auto scaleY = 0.82 + 0.18 * progress;
				const auto anchor = OriginAnchor(inner, _origin);
				PainterHighQualityEnabler hq(p);
				p.setRenderHint(QPainter::SmoothPixmapTransform, true);
				p.setOpacity(opacity * fadeT);
				p.translate(anchor);
				p.scale(scaleX, scaleY);
				p.translate(-anchor);
				p.drawPixmap(0, 0, it->second);
			} else if (_showAnimation) {
				_showAnimation->paintFrame(
					p,
					0,
					0,
					width(),
					std::max(0., _a_show.value(1.)),
					opacity);
			}
		}
	} else if (_a_opacity.animating()) {
		const auto op = std::clamp(_a_opacity.value(0.), 0., 1.);
		if (anim::ExpressiveEnabled() && _hiding && !_cache.isNull()) {
			const auto scale = 0.94 + 0.06 * op;
			const auto center = QPointF(inner.center());
			PainterHighQualityEnabler hq(p);
			p.setRenderHint(QPainter::SmoothPixmapTransform, true);
			p.setOpacity(op);
			p.translate(center);
			p.scale(scale, scale);
			p.translate(-center);
			p.drawPixmap(0, 0, _cache);
		} else {
			p.setOpacity(op);
			p.drawPixmap(0, 0, _cache);
		}
	} else if (_hiding || isHidden()) {
		hideFinished();
	} else if (_showAnimation) {
		const auto it = anim::ExpressiveEnabled()
			? sInnerDropdownShowCaches.find(this)
			: end(sInnerDropdownShowCaches);
		if (it != end(sInnerDropdownShowCaches) && !it->second.isNull()) {
			p.drawPixmap(0, 0, it->second);
			sInnerDropdownShowCaches.erase(it);
		} else {
			_showAnimation->paintFrame(p, 0, 0, width(), 1., 1.);
		}
		_showAnimation.reset();
		showChildren();
	} else {
		if (!_cache.isNull()) _cache = QPixmap();
		if (anim::ExpressiveEnabled()) {
			const auto radius = InnerDropdownRadius(inner);
			_boxShadow.paint(p, inner, int(std::floor(radius)));
			auto hq = PainterHighQualityEnabler(p);
			p.setPen(Qt::NoPen);
			p.setBrush(_st.bg);
			p.drawRoundedRect(QRectF(inner), radius, radius);
		} else {
			_boxShadow.paint(p, inner, st::innerDropdownRadius);
			_roundRect.paint(p, inner);
		}
	}
}

void InnerDropdown::enterEventHook(QEnterEvent *e) {
	if (_autoHiding) {
		showAnimated(_origin);
	}
	return RpWidget::enterEventHook(e);
}

void InnerDropdown::leaveEventHook(QEvent *e) {
	if (_autoHiding) {
		if (_a_show.animating() || _a_opacity.animating()) {
			hideAnimated();
		} else {
			_hideTimer.callOnce(300);
		}
	}
	return RpWidget::leaveEventHook(e);
}

void InnerDropdown::otherEnter() {
	if (_autoHiding) {
		if (const auto widget = static_cast<RpWidget*>(_scroll->widget())) {
			const auto weak = base::make_weak(widget);
			SendPendingMoveResizeEvents(widget);
			if (weak.get()) {
				const auto padding = EffectiveScrollPadding(_st);
				if (widget->height() > padding.top() + padding.bottom()) {
					showAnimated(_origin);
				}
			}
		}
	}
}

void InnerDropdown::otherLeave() {
	if (_autoHiding) {
		if (_a_show.animating() || _a_opacity.animating()) {
			hideAnimated();
		} else {
			_hideTimer.callOnce(0);
		}
	}
}

void InnerDropdown::setOrigin(PanelAnimation::Origin origin) {
	_origin = origin;
}

void InnerDropdown::showAnimated(PanelAnimation::Origin origin) {
	setOrigin(origin);
	showAnimated();
}

void InnerDropdown::showAnimated() {
	_hideTimer.cancel();
	showStarted();
}

void InnerDropdown::hideAnimated(HideOption option) {
	if (isHidden()) {
		return;
	}
	if (option == HideOption::IgnoreShow) {
		_ignoreShowEvents = true;
	}
	if (_hiding) {
		return;
	}

	_hideTimer.cancel();
	startOpacityAnimation(true);
}

void InnerDropdown::finishAnimating() {
	if (_a_show.animating()) {
		_a_show.stop();
		showAnimationCallback();
	}
	sInnerDropdownShowCaches.erase(this);
	if (_showAnimation) {
		_showAnimation.reset();
		showChildren();
	}
	if (_a_opacity.animating()) {
		_a_opacity.stop();
		opacityAnimationCallback();
	}
}

void InnerDropdown::showFast() {
	_hideTimer.cancel();
	finishAnimating();
	if (isHidden()) {
		showChildren();
		saveFocusWidgetAndShow();
	}
	_hiding = false;
}

void InnerDropdown::hideFast() {
	if (isHidden()) {
		return;
	}
	_hideTimer.cancel();
	finishAnimating();
	_hiding = false;
	hideFinished();
}

void InnerDropdown::saveFocusWidgetAndShow() {
	_savedFocusWidget = window()->focusWidget();
	show();
}

void InnerDropdown::maybeReturnFocus() {
	if (const auto was = base::take(_savedFocusWidget).data()) {
		if (InFocusChain(this)) {
			was->setFocus();
		}
	}
}

void InnerDropdown::hideFinished() {
	_a_show.stop();
	_showAnimation.reset();
	_cache = QPixmap();
	sInnerDropdownShowCaches.erase(this);
	_ignoreShowEvents = false;
	if (!isHidden()) {
		const auto weak = base::make_weak(this);
		maybeReturnFocus();
		if (const auto onstack = weak ? _hiddenCallback : nullptr) {
			onstack();
		}
		if (weak) {
			hide();
		}
	}
}

void InnerDropdown::prepareCache() {
	if (_a_opacity.animating()) return;

	const auto animating = _a_show.animating();
	auto showAnimation = base::take(_a_show);
	auto showAnimationData = base::take(_showAnimation);
	showChildren();
	_cache = GrabWidget(this);
	if (animating) {
		hideChildren();
	}
	_showAnimation = base::take(showAnimationData);
	_a_show = base::take(showAnimation);
}

void InnerDropdown::startOpacityAnimation(bool hiding) {
	const auto weak = base::make_weak(this);
	if (hiding) {
		maybeReturnFocus();
		if (const auto onstack = weak ? _hideStartCallback : nullptr) {
			onstack();
		}
	} else if (const auto onstack = _showStartCallback) {
		onstack();
	}
	if (!weak) {
		return;
	}

	_hiding = false;
	sInnerDropdownShowCaches.erase(this);
	prepareCache();
	_hiding = hiding;
	hideChildren();
	const auto expressive = anim::ExpressiveEnabled();
	_a_opacity.start(
		[=] { opacityAnimationCallback(); },
		_hiding ? 1. : 0.,
		_hiding ? 0. : 1.,
		expressive ? std::max(_st.duration, 180) : _st.duration,
		expressive
			? anim::transition(anim::expressiveEffects)
			: anim::linear);
}

void InnerDropdown::showStarted() {
	if (_ignoreShowEvents) {
		return;
	} else if (isHidden()) {
		saveFocusWidgetAndShow();
		startShowAnimation();
		return;
	} else if (!_hiding) {
		return;
	}
	startOpacityAnimation(false);
}

void InnerDropdown::startShowAnimation() {
	if (_showStartCallback) {
		_showStartCallback();
	}
	const auto expressive = anim::ExpressiveEnabled();
	if (!_a_show.animating()) {
		auto opacityAnimation = base::take(_a_opacity);
		showChildren();
		if (expressive) {
			SendPendingMoveResizeEvents(this);
			sInnerDropdownShowCaches.insert_or_assign(this, GrabWidget(this));
		} else {
			sInnerDropdownShowCaches.erase(this);
		}
		auto cache = grabForPanelAnimation();
		_a_opacity = base::take(opacityAnimation);

		const auto pixelRatio = style::DevicePixelRatio();
		_showAnimation = std::make_unique<PanelAnimation>(_st.animation, _origin);
		const auto inner = rect().marginsRemoved(_st.padding);
		const auto maxCornerForStart = [&](float64 startFactor, int extent) {
			return (startFactor >= 0.)
				? int(std::floor(startFactor * extent))
				: extent;
		};
		const auto desiredRadius = expressive
			? style::ConvertScale(20)
			: st::innerDropdownRadius;
		const auto maxAnimRadius = std::max(
			0,
			std::min({
				inner.width() / 2,
				inner.height() / 2,
				maxCornerForStart(_st.animation.startWidth, inner.width()),
				maxCornerForStart(_st.animation.startHeight, inner.height()),
			}));
		const auto animRadius = std::clamp(desiredRadius, 0, maxAnimRadius);
		_showAnimation->setFinalImage(std::move(cache), QRect(inner.topLeft() * pixelRatio, inner.size() * pixelRatio), animRadius);
		if (animRadius > 0) {
			_showAnimation->setCornerMasks(Images::CornersMask(animRadius));
		}
		_showAnimation->start();
	}
	hideChildren();
	_a_show.start(
		[this] { showAnimationCallback(); },
		0.,
		1.,
		expressive ? std::max(_st.showDuration, 260) : _st.showDuration,
		expressive
			? anim::transition(anim::expressiveSpatial)
			: anim::linear);
}

QImage InnerDropdown::grabForPanelAnimation() {
	SendPendingMoveResizeEvents(this);
	const auto pixelRatio = style::DevicePixelRatio();
	auto result = QImage(size() * pixelRatio, QImage::Format_ARGB32_Premultiplied);
	result.setDevicePixelRatio(pixelRatio);
	result.fill(Qt::transparent);
	{
		QPainter p(&result);
		const auto inner = rect().marginsRemoved(_st.padding);
		if (anim::ExpressiveEnabled()) {
			const auto radius = InnerDropdownRadius(inner);
			{
				auto hq = PainterHighQualityEnabler(p);
				p.setPen(Qt::NoPen);
				p.setBrush(_st.bg);
				p.drawRoundedRect(QRectF(inner), radius, radius);
			}
			auto clipPath = QPainterPath();
			clipPath.addRoundedRect(QRectF(inner), radius, radius);
			p.save();
			p.setClipPath(clipPath);
			for (const auto child : children()) {
				if (const auto widget = qobject_cast<QWidget*>(child)) {
					RenderWidget(p, widget, widget->pos());
				}
			}
			p.restore();
		} else {
			_roundRect.paint(p, inner);
			for (const auto child : children()) {
				if (const auto widget = qobject_cast<QWidget*>(child)) {
					RenderWidget(p, widget, widget->pos());
				}
			}
		}
	}
	return result;
}

void InnerDropdown::opacityAnimationCallback() {
	update();
	if (!_a_opacity.animating()) {
		if (_hiding) {
			_hiding = false;
			hideFinished();
		} else if (!_a_show.animating()) {
			showChildren();
		}
	}
}

void InnerDropdown::showAnimationCallback() {
	update();
}

bool InnerDropdown::eventFilter(QObject *obj, QEvent *e) {
	if (e->type() == QEvent::Enter) {
		otherEnter();
	} else if (e->type() == QEvent::Leave) {
		otherLeave();
	} else if (e->type() == QEvent::MouseButtonRelease && static_cast<QMouseEvent*>(e)->button() == Qt::LeftButton) {
		if (isHidden() || _hiding) {
			otherEnter();
		} else {
			otherLeave();
		}
	}
	return false;
}

int InnerDropdown::resizeGetHeight(int newWidth) {
	const auto scrollMargin = EffectiveScrollMargin(_st);
	auto newHeight = _st.padding.top() + scrollMargin.top() + scrollMargin.bottom() + _st.padding.bottom();
	if (auto widget = static_cast<RpWidget*>(_scroll->widget())) {
		auto containerWidth = newWidth - _st.padding.left() - _st.padding.right() - scrollMargin.left() - scrollMargin.right();
		widget->resizeToWidth(containerWidth);
		newHeight += widget->height();
	}
	if (_maxHeight > 0) {
		accumulate_min(newHeight, _maxHeight);
	}
	return newHeight;
}

InnerDropdown::Container::Container(
	QWidget *parent,
	object_ptr<RpWidget> child,
	const style::InnerDropdown &st)
: RpWidget(parent)
, _child(std::move(child))
, _st(st) {
	const auto padding = EffectiveScrollPadding(_st);
	_child->setParent(this);
	_child->moveToLeft(padding.left(), padding.top());
}

void InnerDropdown::Container::visibleTopBottomUpdated(
		int visibleTop,
		int visibleBottom) {
	setChildVisibleTopBottom(_child, visibleTop, visibleBottom);
}

void InnerDropdown::Container::resizeToContent() {
	const auto padding = EffectiveScrollPadding(_st);
	auto newWidth = padding.left() + padding.right();
	auto newHeight = padding.top() + padding.bottom();
	if (auto child = static_cast<RpWidget*>(children().front())) {
		newWidth += child->width();
		newHeight += child->height();
	}
	if (newWidth != width() || newHeight != height()) {
		resize(newWidth, newHeight);
	}
}

int InnerDropdown::Container::resizeGetHeight(int newWidth) {
	const auto padding = EffectiveScrollPadding(_st);
	auto innerWidth = newWidth - padding.left() - padding.right();
	auto result = padding.top() + padding.bottom();
	_child->resizeToWidth(innerWidth);
	_child->moveToLeft(padding.left(), padding.top());
	result += _child->height();
	return result;
}

} // namespace Ui
