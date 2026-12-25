// This file is part of Desktop App Toolkit,
// a set of libraries for developing nice desktop applications.
//
// For license and copyright information please follow this link:
// https://github.com/desktop-app/legal/blob/master/LEGAL
//
#include "ui/layers/layer_widget.h"

#include "ui/cached_special_layer_shadow_corners.h"
#include "ui/layers/box_layer_widget.h"
#include "ui/widgets/shadow.h"
#include "ui/image/image_prepare.h"
#include "ui/painter.h"
#include "ui/ui_utility.h"
#include "ui/round_rect.h"
#include "ui/effects/animation_value.h"
#include "base/qt/qt_tab_key.h"
#include "base/integration.h"
#include "styles/style_layers.h"
#include "styles/style_widgets.h"
#include "styles/palette.h"

#include <QtGui/QBackingStore>
#include <QtGui/QPainterPath>
#include <QtGui/QtEvents>

#include <algorithm>
#include <array>
#include <cmath>

namespace Ui {
namespace {

void PaintCaelestiaLayerShadowDirect(
		QPainter &p,
		const QRect &layerBox,
		float64 r) {
	const auto pad = float64(style::ConvertScale(32));
	auto clipPath = QPainterPath();
	clipPath.setFillRule(Qt::OddEvenFill);
	clipPath.addRect(QRectF(layerBox).adjusted(-pad, -pad, pad, pad));
	clipPath.addRoundedRect(QRectF(layerBox), r, r);

	p.save();
	PainterHighQualityEnabler hq(p);
	p.setClipPath(clipPath, Qt::IntersectClip);
	p.setPen(Qt::NoPen);
	const auto yOffset = float64(style::ConvertScale(4));
	struct ShadowLayer {
		int spreadDp;
		qreal alpha;
	};
	constexpr auto kLayers = std::array<ShadowLayer, 5>{{
		{ 22, 0.05 },
		{ 14, 0.08 },
		{ 8, 0.12 },
		{ 4, 0.16 },
		{ 2, 0.20 },
	}};
	const auto baseColor = QColor(0, 0, 0);
	for (const auto &layer : kLayers) {
		const auto spread = float64(style::ConvertScale(layer.spreadDp));
		auto c = baseColor;
		c.setAlphaF(layer.alpha);
		p.setBrush(c);
		const auto sr = QRectF(layerBox)
			.adjusted(-spread, -spread + yOffset, spread, spread + yOffset);
		p.drawRoundedRect(sr, r + spread, r + spread);
	}
	p.restore();
}

void PaintCaelestiaLayerShadow(QPainter &p, const QRect &layerBox) {
	if (layerBox.isEmpty()) {
		return;
	}
	const auto r = std::min(
		float64(st::boxRadius),
		std::min(layerBox.width(), layerBox.height()) / 2.);
	const auto rInt = int(std::lround(r));
	const auto scale = style::Scale();
	const auto dpr = style::DevicePixelRatio();
	const auto yOff = style::ConvertScale(4);
	const auto extL = style::ConvertScale(24);
	const auto extR = style::ConvertScale(24);
	const auto extT = style::ConvertScale(24);
	const auto extB = style::ConvertScale(28);
	const auto inX = rInt + 1;
	const auto inT = rInt + yOff + 1;
	const auto inB = rInt + 1;
	constexpr auto kMid = 4;

	if (std::abs(r - float64(rInt)) > 0.01
		|| layerBox.width() < 2 * inX + 2
		|| layerBox.height() < inT + inB + 2) {
		PaintCaelestiaLayerShadowDirect(p, layerBox, r);
		return;
	}

	struct ShadowNinePatch {
		QImage image;
		int radius = -1;
		int scale = -1;
		int dpr = -1;
		int cornerL = 0;
		int cornerT = 0;
		int cornerR = 0;
		int cornerB = 0;
	};
	static ShadowNinePatch sCache;
	if (sCache.image.isNull()
		|| sCache.radius != rInt
		|| sCache.scale != scale
		|| sCache.dpr != dpr) {
		const auto bodyW = inX + kMid + inX;
		const auto bodyH = inT + kMid + inB;
		const auto fullW = extL + bodyW + extR;
		const auto fullH = extT + bodyH + extB;
		auto img = QImage(
			QSize(fullW, fullH) * dpr,
			QImage::Format_ARGB32_Premultiplied);
		img.setDevicePixelRatio(dpr);
		img.fill(Qt::transparent);
		{
			auto sp = QPainter(&img);
			PaintCaelestiaLayerShadowDirect(
				sp,
				QRect(extL, extT, bodyW, bodyH),
				float64(rInt));
		}
		sCache = ShadowNinePatch{
			.image = std::move(img),
			.radius = rInt,
			.scale = scale,
			.dpr = dpr,
			.cornerL = extL + inX,
			.cornerT = extT + inT,
			.cornerR = extR + inX,
			.cornerB = extB + inB,
		};
	}

	const auto clL = sCache.cornerL;
	const auto clT = sCache.cornerT;
	const auto clR = sCache.cornerR;
	const auto clB = sCache.cornerB;
	const auto outerX = layerBox.x() - extL;
	const auto outerY = layerBox.y() - extT;
	const auto outerW = layerBox.width() + extL + extR;
	const auto outerH = layerBox.height() + extT + extB;
	const auto cw = std::max(0, outerW - clL - clR);
	const auto ch = std::max(0, outerH - clT - clB);

	const auto clLPx = clL * dpr;
	const auto clTPx = clT * dpr;
	const auto clRPx = clR * dpr;
	const auto clBPx = clB * dpr;
	const auto midPadPx = dpr;
	const auto midSrcX = clLPx + midPadPx;
	const auto midSrcY = clTPx + midPadPx;
	const auto midPx = (kMid - 2) * dpr;
	const auto srcR = clLPx + kMid * dpr;
	const auto srcB = clTPx + kMid * dpr;

	const auto blitNinePatch = [&](QPainter &dstP, int baseX, int baseY) {
		const auto blit = [&](QRect dst, QRect src) {
			if (dst.width() > 0 && dst.height() > 0) {
				dstP.drawImage(dst, sCache.image, src);
			}
		};
		// Corners.
		blit({ baseX, baseY, clL, clT }, { 0, 0, clLPx, clTPx });
		blit({ baseX + clL + cw, baseY, clR, clT }, { srcR, 0, clRPx, clTPx });
		blit({ baseX, baseY + clT + ch, clL, clB }, { 0, srcB, clLPx, clBPx });
		blit({ baseX + clL + cw, baseY + clT + ch, clR, clB }, { srcR, srcB, clRPx, clBPx });
		// Sides (sample interior of the constant middle band).
		blit({ baseX + clL, baseY, cw, clT }, { midSrcX, 0, midPx, clTPx });
		blit({ baseX + clL, baseY + clT + ch, cw, clB }, { midSrcX, srcB, midPx, clBPx });
		blit({ baseX, baseY + clT, clL, ch }, { 0, midSrcY, clLPx, midPx });
		blit({ baseX + clL + cw, baseY + clT, clR, ch }, { srcR, midSrcY, clRPx, midPx });
	};

	const auto transformed = p.transform().isScaling() || p.transform().isRotating();
	if (transformed && outerW * dpr <= 4096 && outerH * dpr <= 4096) {
		struct ComposedShadow {
			QImage image;
			QSize boxSize;
			int radius = -1;
			int scale = -1;
			int dpr = -1;
		};
		static ComposedShadow sComposed;
		if (sComposed.image.isNull()
			|| sComposed.boxSize != layerBox.size()
			|| sComposed.radius != rInt
			|| sComposed.scale != scale
			|| sComposed.dpr != dpr) {
			auto composed = QImage(
				QSize(outerW, outerH) * dpr,
				QImage::Format_ARGB32_Premultiplied);
			composed.setDevicePixelRatio(dpr);
			composed.fill(Qt::transparent);
			{
				auto cp = QPainter(&composed);
				cp.setCompositionMode(QPainter::CompositionMode_Source);
				blitNinePatch(cp, 0, 0);
			}
			sComposed = ComposedShadow{
				.image = std::move(composed),
				.boxSize = layerBox.size(),
				.radius = rInt,
				.scale = scale,
				.dpr = dpr,
			};
		}
		p.drawImage(QPointF(outerX, outerY), sComposed.image);
		return;
	}

	blitNinePatch(p, outerX, outerY);
}

[[nodiscard]] QPixmap GrabBodyFromBackingStore(QWidget *parent) {
	if (!parent || !parent->isVisible()) {
		return {};
	}
	const auto win = parent->window();
	if (!win) {
		return {};
	}
	const auto store = win->backingStore();
	if (!store) {
		return {};
	}
	const auto device = store->paintDevice();
	if (!device || device->devType() != QInternal::Image) {
		return {};
	}
	const auto image = static_cast<const QImage*>(device);
	if (image->isNull()) {
		return {};
	}
	const auto dpr = image->devicePixelRatio();
	if (dpr <= 0.) {
		return {};
	}
	const auto topLeft = parent->mapTo(win, QPoint(0, 0));
	const auto srcRect = QRect(
		int(std::lround(topLeft.x() * dpr)),
		int(std::lround(topLeft.y() * dpr)),
		int(std::lround(parent->width() * dpr)),
		int(std::lround(parent->height() * dpr)));
	if (srcRect.isEmpty() || !image->rect().contains(srcRect)) {
		return {};
	}
	auto cropped = image->copy(srcRect);
	cropped.setDevicePixelRatio(dpr);
	return QPixmap::fromImage(std::move(cropped), Qt::NoOpaqueDetection);
}

} // namespace

class LayerStackWidget::BackgroundWidget : public RpWidget {
public:
	using RpWidget::RpWidget;

	void setDoneCallback(Fn<void()> callback) {
		_doneCallback = std::move(callback);
	}

	void setLayerBoxes(const QRect &specialLayerBox, const QRect &layerBox);
	void setCacheImages(
		QPixmap &&bodyCache,
		QPixmap &&mainMenuCache,
		QPixmap &&specialLayerCache,
		QPixmap &&layerCache);
	void removeBodyCache();
	[[nodiscard]] bool hasBodyCache() const;
	void refreshBodyCache(QPixmap &&bodyCache);
	void startAnimation(Action action, crl::time duration = 0);
	void skipAnimation(Action action, crl::time duration = 0);
	void finishAnimating();

	bool animating() const {
		return _a_mainMenuShown.animating() || _a_specialLayerShown.animating() || _a_layerShown.animating();
	}

protected:
	void paintEvent(QPaintEvent *e) override;

private:
	bool isShown() const {
		return _mainMenuShown || _specialLayerShown || _layerShown;
	}
	void checkIfDone();
	void setMainMenuShown(bool shown);
	void setSpecialLayerShown(bool shown);
	void setLayerShown(bool shown);
	void checkWasShown(bool wasShown);
	void animationCallback();

	QPixmap _bodyCache;
	QPixmap _mainMenuCache;
	int _mainMenuCacheWidth = 0;
	QPixmap _specialLayerCache;
	QPixmap _layerCache;

	Fn<void()> _doneCallback;

	bool _wasAnimating = false;
	bool _inPaintEvent = false;
	bool _repaintIssued = false;
	Ui::Animations::Simple _a_shown;
	Ui::Animations::Simple _a_mainMenuShown;
	Ui::Animations::Simple _a_specialLayerShown;
	Ui::Animations::Simple _a_layerShown;

	QRect _specialLayerBox, _specialLayerCacheBox;
	QRect _layerBox, _layerCacheBox;
	int _mainMenuRight = 0;

	bool _mainMenuShown = false;
	bool _specialLayerShown = false;
	bool _layerShown = false;
	crl::time _duration = st::boxDuration;

};

void LayerStackWidget::BackgroundWidget::setCacheImages(
		QPixmap &&bodyCache,
		QPixmap &&mainMenuCache,
		QPixmap &&specialLayerCache,
		QPixmap &&layerCache) {
	_bodyCache = std::move(bodyCache);
	_mainMenuCache = std::move(mainMenuCache);
	_specialLayerCache = std::move(specialLayerCache);
	_layerCache = std::move(layerCache);
	_specialLayerCacheBox = _specialLayerBox;
	_layerCacheBox = _layerBox;
	_repaintIssued = false;
	setAttribute(Qt::WA_OpaquePaintEvent, !_bodyCache.isNull());
}

void LayerStackWidget::BackgroundWidget::removeBodyCache() {
	if (hasBodyCache()) {
		_bodyCache = {};
		setAttribute(Qt::WA_OpaquePaintEvent, false);
	}
}

bool LayerStackWidget::BackgroundWidget::hasBodyCache() const {
	return !_bodyCache.isNull();
}

void LayerStackWidget::BackgroundWidget::refreshBodyCache(
		QPixmap &&bodyCache) {
	_bodyCache = std::move(bodyCache);
	setAttribute(Qt::WA_OpaquePaintEvent, !_bodyCache.isNull());
}

void LayerStackWidget::BackgroundWidget::startAnimation(
		Action action,
		crl::time duration) {
	_duration = (duration > 0) ? duration : st::boxDuration;
	if (action == Action::ShowMainMenu) {
		setMainMenuShown(true);
	} else if (action != Action::HideLayer
		&& action != Action::HideSpecialLayer) {
		setMainMenuShown(false);
	}
	if (action == Action::ShowSpecialLayer) {
		setSpecialLayerShown(true);
	} else if (action == Action::ShowMainMenu
		|| action == Action::HideAll
		|| action == Action::HideSpecialLayer) {
		setSpecialLayerShown(false);
	}
	if (action == Action::ShowLayer) {
		setLayerShown(true);
	} else if (action != Action::ShowSpecialLayer
		&& action != Action::HideSpecialLayer) {
		setLayerShown(false);
	}
	_wasAnimating = true;
	checkIfDone();
}

void LayerStackWidget::BackgroundWidget::skipAnimation(
		Action action,
		crl::time duration) {
	_repaintIssued = false;
	startAnimation(action, duration);
	finishAnimating();
}

void LayerStackWidget::BackgroundWidget::checkIfDone() {
	if (!_wasAnimating || _inPaintEvent || animating()) {
		return;
	}
	_wasAnimating = false;
	_mainMenuCache = _specialLayerCache = _layerCache = QPixmap();
	removeBodyCache();
	if (_doneCallback) {
		_doneCallback();
	}
}

void LayerStackWidget::BackgroundWidget::setMainMenuShown(bool shown) {
	auto wasShown = isShown();
	if (_mainMenuShown != shown) {
		_mainMenuShown = shown;
		const auto expressive = anim::ExpressiveEnabled();
		_a_mainMenuShown.start(
			[this] { animationCallback(); },
			_mainMenuShown ? 0. : 1.,
			_mainMenuShown ? 1. : 0.,
			expressive ? std::max(_duration, crl::time(280)) : _duration,
			expressive ? anim::transition(anim::emphasizedDecelerate) : anim::easeOutCirc);
	}
	_mainMenuCacheWidth = (_mainMenuCache.width() / style::DevicePixelRatio())
		- st::boxRoundShadow.extend.right();
	_mainMenuRight = _mainMenuShown ? _mainMenuCacheWidth : 0;
	checkWasShown(wasShown);
}

void LayerStackWidget::BackgroundWidget::setSpecialLayerShown(bool shown) {
	auto wasShown = isShown();
	if (_specialLayerShown != shown) {
		_specialLayerShown = shown;
		const auto expressive = anim::ExpressiveEnabled();
		const auto duration = expressive
			? std::max(_duration, crl::time(_specialLayerShown ? 280 : 190))
			: _duration;
		const auto curve = expressive
			? anim::transition(_specialLayerShown
				? anim::expressiveSpatial
				: anim::expressiveEffects)
			: anim::linear;
		_a_specialLayerShown.start(
			[this] { animationCallback(); },
			_specialLayerShown ? 0. : 1.,
			_specialLayerShown ? 1. : 0.,
			duration,
			curve);
	}
	checkWasShown(wasShown);
}

void LayerStackWidget::BackgroundWidget::setLayerShown(bool shown) {
	auto wasShown = isShown();
	if (_layerShown != shown) {
		_layerShown = shown;
		const auto expressive = anim::ExpressiveEnabled();
		const auto duration = expressive
			? std::max(_duration, crl::time(_layerShown ? 280 : 190))
			: _duration;
		const auto curve = expressive
			? anim::transition(_layerShown
				? anim::expressiveSpatial
				: anim::expressiveEffects)
			: anim::linear;
		_a_layerShown.start(
			[this] { animationCallback(); },
			_layerShown ? 0. : 1.,
			_layerShown ? 1. : 0.,
			duration,
			curve);
	}
	checkWasShown(wasShown);
}

void LayerStackWidget::BackgroundWidget::checkWasShown(bool wasShown) {
	if (isShown() != wasShown) {
		const auto expressive = anim::ExpressiveEnabled();
		const auto duration = expressive
			? std::max(_duration, crl::time(wasShown ? 200 : 260))
			: _duration;
		const auto curve = expressive
			? anim::transition(anim::expressiveEffects)
			: (wasShown ? anim::linear : anim::easeOutCirc);
		// Hiding fades the dim linearly, matching the box fade.
		_a_shown.start(
			[this] { animationCallback(); },
			wasShown ? 1. : 0.,
			wasShown ? 0. : 1.,
			duration,
			curve);
	}
}

void LayerStackWidget::BackgroundWidget::setLayerBoxes(const QRect &specialLayerBox, const QRect &layerBox) {
	_specialLayerBox = specialLayerBox;
	_layerBox = layerBox;
	update();
}

void LayerStackWidget::BackgroundWidget::paintEvent(QPaintEvent *e) {
	auto p = QPainter(this);

	_inPaintEvent = true;
	auto guard = gsl::finally([this] {
		_inPaintEvent = false;
		crl::on_main(this, [=] { checkIfDone(); });
	});

	if (!_bodyCache.isNull()) {
		p.drawPixmap(0, 0, _bodyCache);
	}

	auto specialLayerBox = _specialLayerCache.isNull() ? _specialLayerBox : _specialLayerCacheBox;
	auto layerBox = _layerCache.isNull() ? _layerBox : _layerCacheBox;

	auto mainMenuProgress = _a_mainMenuShown.value(-1);
	auto mainMenuRight = (_mainMenuCache.isNull() || mainMenuProgress < 0) ? _mainMenuRight : (mainMenuProgress < 0) ? _mainMenuRight : anim::interpolate(0, _mainMenuCacheWidth, mainMenuProgress);
	if (mainMenuRight) {
		// Move showing boxes to the right while main menu is hiding.
		if (!_specialLayerCache.isNull()) {
			specialLayerBox.moveLeft(specialLayerBox.left() + mainMenuRight / 2);
		}
		if (!_layerCache.isNull()) {
			layerBox.moveLeft(layerBox.left() + mainMenuRight / 2);
		}
	}
	const auto bgOpacity = std::clamp(_a_shown.value(isShown() ? 1. : 0.), 0., 1.);
	const auto specialLayerProgress = _a_specialLayerShown.value(_specialLayerShown ? 1. : 0.);
	const auto specialLayerOpacity = std::clamp(specialLayerProgress, 0., 1.);
	const auto layerProgress = _a_layerShown.value(_layerShown ? 1. : 0.);
	const auto layerOpacity = (anim::ExpressiveEnabled() && _layerShown)
		? std::clamp(layerProgress * 1.25, 0., 1.)
		: std::clamp(layerProgress, 0., 1.);
	if (bgOpacity == 0.) {
		return;
	}

	p.setOpacity(bgOpacity);
	auto overSpecialOpacity = (layerOpacity * specialLayerOpacity);
	const auto drawerR = (anim::ExpressiveEnabled() && mainMenuRight > 0)
		? std::min(mainMenuRight, style::ConvertScale(28))
		: 0;
	const auto bgLeft = std::max(0, mainMenuRight - drawerR);
	auto bg = myrtlrect(bgLeft, 0, width() - bgLeft, height());

	if (_mainMenuCache.isNull() && mainMenuRight > 0) {
		// All cache images are taken together with their shadows,
		// so we paint shadow only when there is no cache.
		if (anim::ExpressiveEnabled()) {
			PaintCaelestiaLayerShadowDirect(
				p,
				myrtlrect(-drawerR, 0, mainMenuRight + drawerR, height()),
				float64(drawerR));
		} else {
			Ui::Shadow::paint(p, myrtlrect(0, 0, mainMenuRight, height()), width(), st::boxRoundShadow, RectPart::Right);
		}
	}

	if (_specialLayerCache.isNull() && !specialLayerBox.isEmpty()) {
		// All cache images are taken together with their shadows,
		// so we paint shadow only when there is no cache.
		auto sides = RectPart::Left | RectPart::Right;
		auto topCorners = (specialLayerBox.y() > 0);
		auto bottomCorners = (specialLayerBox.y() + specialLayerBox.height() < height());
		if (topCorners) {
			sides |= RectPart::Top;
		}
		if (bottomCorners) {
			sides |= RectPart::Bottom;
		}
		if (topCorners || bottomCorners) {
			p.setClipRegion(QRegion(rect()) - specialLayerBox.marginsRemoved(QMargins(st::boxRadius, 0, st::boxRadius, 0)) - specialLayerBox.marginsRemoved(QMargins(0, st::boxRadius, 0, st::boxRadius)));
		}
		Ui::Shadow::paint(p, specialLayerBox, width(), st::boxRoundShadow, Ui::SpecialLayerShadowCorners(), sides);
		if (topCorners || bottomCorners) {
			p.setClipping(false);
		}
	}

	if (!layerBox.isEmpty() && !_specialLayerCache.isNull() && overSpecialOpacity < bgOpacity) {
		// In case of moving special layer below the background while showing a box
		// we need to fill special layer rect below its cache with a complex opacity
		// (alpha_final - alpha_current) / (1 - alpha_current) so we won't get glitches
		// in the transparent special layer cache corners after filling special layer
		// rect above its cache with alpha_current opacity.
		const auto region = QRegion(bg) - specialLayerBox;
		for (const auto &rect : region) {
			p.fillRect(rect, st::layerBg);
		}
		p.setOpacity((bgOpacity - overSpecialOpacity) / (1. - (overSpecialOpacity * st::layerBg->c.alphaF())));
		p.fillRect(specialLayerBox, st::layerBg);
		p.setOpacity(bgOpacity);
	} else {
		p.fillRect(bg, st::layerBg);
	}

	const auto expressive = anim::ExpressiveEnabled() && !anim::Disabled();
	if (!_specialLayerCache.isNull() && specialLayerOpacity > 0) {
		p.setOpacity(specialLayerOpacity);
		auto cacheLeft = specialLayerBox.x() - st::boxRoundShadow.extend.left();
		auto cacheTop = specialLayerBox.y() - (specialLayerBox.y() > 0 ? st::boxRoundShadow.extend.top() : 0);
		if (expressive && _a_specialLayerShown.animating()) {
			const auto scale = _specialLayerShown
				? (0.95 + 0.05 * specialLayerProgress)
				: (0.97 + 0.03 * specialLayerProgress);
			const auto yShift = (1.0 - specialLayerProgress)
				* style::ConvertScale(_specialLayerShown ? 12 : 6);
			const auto center = QPointF(specialLayerBox.center());
			p.save();
			p.setRenderHint(QPainter::SmoothPixmapTransform);
			p.translate(center.x(), center.y() + yShift);
			p.scale(scale, scale);
			p.translate(-center.x(), -center.y());
			Ui::DrawPixmapLeft(
				p,
				cacheLeft,
				cacheTop,
				width(),
				_specialLayerCache);
			p.restore();
		} else {
			Ui::DrawPixmapLeft(
				p,
				cacheLeft,
				cacheTop,
				width(),
				_specialLayerCache);
		}
	}
	if (!layerBox.isEmpty()) {
		if (!_specialLayerCache.isNull()) {
			p.setOpacity(overSpecialOpacity);
			p.fillRect(specialLayerBox, st::layerBg);
		}
		if (_layerCache.isNull()) {
			p.setOpacity(layerOpacity);
			if (st::boxRadius > style::ConvertScale(8)) {
				PaintCaelestiaLayerShadow(p, layerBox);
			} else {
				Ui::Shadow::paint(p, layerBox, width(), st::boxRoundShadow);
			}
		}
	}
	if (!_layerCache.isNull() && layerOpacity > 0) {
		const auto hasRoundedGrab =
			(_layerCache.size() == layerBox.size() * style::DevicePixelRatio());
		p.setOpacity(layerOpacity);
		const auto &extend = st::boxRoundShadow.extend;
		if (expressive && _a_layerShown.animating()) {
			const auto scale = _layerShown
				? (0.91 + 0.09 * layerProgress)
				: (0.94 + 0.06 * layerProgress);
			const auto yShift = (1.0 - layerProgress)
				* style::ConvertScale(_layerShown ? 14 : 8);
			const auto center = QPointF(layerBox.center());
			p.save();
			p.setRenderHint(QPainter::SmoothPixmapTransform);
			p.translate(center.x(), center.y() + yShift);
			p.scale(scale, scale);
			p.translate(-center.x(), -center.y());
			if (hasRoundedGrab) {
				PaintCaelestiaLayerShadow(p, layerBox);
				Ui::DrawPixmapLeft(p, layerBox.topLeft(), width(), _layerCache);
			} else {
				Ui::DrawPixmapLeft(
					p,
					layerBox.topLeft() - QPoint(extend.left(), extend.top()),
					width(),
					_layerCache);
			}
			p.restore();
		} else if (hasRoundedGrab) {
			PaintCaelestiaLayerShadow(p, layerBox);
			Ui::DrawPixmapLeft(p, layerBox.topLeft(), width(), _layerCache);
		} else {
			Ui::DrawPixmapLeft(
				p,
				layerBox.topLeft() - QPoint(extend.left(), extend.top()),
				width(),
				_layerCache);
		}
	}
	if (!_mainMenuCache.isNull() && mainMenuRight > 0) {
		p.setOpacity(1.);
		auto shownWidth = mainMenuRight + st::boxRoundShadow.extend.right();
		auto sourceWidth = shownWidth * style::DevicePixelRatio();
		auto sourceRect = style::rtlrect(_mainMenuCache.width() - sourceWidth, 0, sourceWidth, _mainMenuCache.height(), _mainMenuCache.width());
		Ui::DrawPixmapLeft(
			p,
			QRect(0, 0, shownWidth, height()),
			width(),
			_mainMenuCache,
			sourceRect);
	}
	if (!_repaintIssued && !_a_shown.animating()) {
		_repaintIssued = true;
		update();
	}
}

void LayerStackWidget::BackgroundWidget::finishAnimating() {
	_a_shown.stop();
	_a_mainMenuShown.stop();
	_a_specialLayerShown.stop();
	_a_layerShown.stop();
	checkIfDone();
}

void LayerStackWidget::BackgroundWidget::animationCallback() {
	update();
	checkIfDone();
}

LayerStackWidget::LayerStackWidget(QWidget *parent, ShowFactory showFactory)
: RpWidget(parent)
, _background(this)
, _showFactory(std::move(showFactory)) {
	setGeometry(parentWidget()->rect());
	hide();
	_background->setDoneCallback([this] { animationDone(); });
}

void LayerWidget::setInnerFocus() {
	if (!isAncestorOf(window()->focusWidget())) {
		doSetInnerFocus();
	}
}

bool LayerWidget::overlaps(const QRect &globalRect) {
	if (isHidden()) {
		return false;
	}
	auto testRect = QRect(mapFromGlobal(globalRect.topLeft()), globalRect.size());
	if (testAttribute(Qt::WA_OpaquePaintEvent)) {
		return rect().contains(testRect);
	}
	if (QRect(0, st::boxRadius, width(), height() - 2 * st::boxRadius).contains(testRect)) {
		return true;
	}
	if (QRect(st::boxRadius, 0, width() - 2 * st::boxRadius, height()).contains(testRect)) {
		return true;
	}
	return false;
}

void LayerWidget::mousePressEvent(QMouseEvent *e) {
	e->accept();
}

void LayerWidget::resizeEvent(QResizeEvent *e) {
	if (_resizedCallback) {
		_resizedCallback();
	}
}

bool LayerWidget::focusNextPrevChild(bool next) {
	return base::FocusNextPrevChildBlocked(this, next);
}

void LayerStackWidget::setHideByBackgroundClick(bool hide) {
	_hideByBackgroundClick = hide;
}

void LayerStackWidget::keyPressEvent(QKeyEvent *e) {
	if (e->key() == Qt::Key_Escape) {
		hideCurrent(anim::type::normal);
	}
}

void LayerStackWidget::mousePressEvent(QMouseEvent *e) {
	Ui::PostponeCall(this, [=] { backgroundClicked(); });
}

void LayerStackWidget::backgroundClicked() {
	if (!_hideByBackgroundClick) {
		return;
	}
	if (const auto layer = currentLayer()) {
		if (!layer->closeByOutsideClick()) {
			return;
		}
	} else if (const auto special = _specialLayer.data()) {
		if (!special->closeByOutsideClick()) {
			return;
		}
	}
	hideCurrent(anim::type::normal);
}

void LayerStackWidget::hideCurrent(anim::type animated) {
	return currentLayer() ? hideLayers(animated) : hideAll(animated);
}

void LayerStackWidget::hideLayers(anim::type animated) {
	const auto duration = (animated == anim::type::normal && currentLayer())
		? currentLayer()->animationDuration()
		: 0;
	startAnimation([] {}, [&] {
		clearLayers();
	}, Action::HideLayer, animated, duration);
}

void LayerStackWidget::hideAll(anim::type animated) {
	if (animated == anim::type::normal
		&& !layerShown()
		&& _background->animating()) {
		// Already hiding, new cache images would lose the hiding ones.
		return;
	}
	const auto duration = (animated == anim::type::normal)
		? currentLayer()
			? currentLayer()->animationDuration()
			: _specialLayer
			? _specialLayer->animationDuration()
			: _mainMenu
			? _mainMenu->animationDuration()
			: 0
		: 0;
	startAnimation([] {}, [&] {
		clearLayers();
		clearSpecialLayer();
		_mainMenu.destroy();
	}, Action::HideAll, animated, duration);
}

void LayerStackWidget::hideAllAnimatedPrepare() {
	prepareAnimation([] {}, [&] {
		clearLayers();
		clearSpecialLayer();
		_mainMenu.destroy();
	}, Action::HideAll, anim::type::normal, 0);
}

void LayerStackWidget::hideAllAnimatedRun() {
	if (_background->hasBodyCache()) {
		removeBodyCache();
		hideChildren();
		auto bodyCache = Ui::GrabWidget(parentWidget());
		showChildren();
		_background->refreshBodyCache(std::move(bodyCache));
	}
	_background->startAnimation(Action::HideAll);
}

void LayerStackWidget::hideTopLayer(anim::type animated) {
	if (_specialLayer || _mainMenu) {
		hideLayers(animated);
	} else {
		hideAll(animated);
	}
}

bool LayerStackWidget::closeCurrentByBackButton() {
	if (const auto layer = currentLayer()) {
		return layer->closeByBackButton();
	} else if (const auto special = _specialLayer.data()) {
		return special->closeByBackButton();
	} else if (const auto menu = _mainMenu.data()) {
		return menu->closeByBackButton();
	}
	return false;
}

void LayerStackWidget::removeBodyCache() {
	_background->removeBodyCache();
	setAttribute(Qt::WA_OpaquePaintEvent, false);
}

bool LayerStackWidget::layerShown() const {
	return _specialLayer || currentLayer() || _mainMenu;
}

bool LayerStackWidget::boxShown() const {
	return currentLayer() != nullptr;
}

rpl::producer<bool> LayerStackWidget::boxShownValue() const {
	return _boxShown.value();
}

void LayerStackWidget::updateBoxShown() {
	_boxShown = (currentLayer() != nullptr);
}

const LayerWidget *LayerStackWidget::topShownLayer() const {
	if (const auto result = currentLayer()) {
		return result;
	} else if (const auto special = _specialLayer.data()) {
		return special;
	} else if (const auto menu = _mainMenu.data()) {
		return menu;
	}
	return nullptr;
}

void LayerStackWidget::setStyleOverrides(
		const style::Box *boxSt,
		const style::Box *layerSt) {
	_boxSt = boxSt;
	_layerSt = layerSt;
}

void LayerStackWidget::setCacheImages() {
	auto bodyCache = QPixmap(), mainMenuCache = QPixmap();
	auto specialLayerCache = QPixmap();
	if (_specialLayer) {
		Ui::SendPendingMoveResizeEvents(_specialLayer);
		auto sides = RectPart::Left | RectPart::Right;
		if (_specialLayer->y() > 0) {
			sides |= RectPart::Top;
		}
		if (_specialLayer->y() + _specialLayer->height() < height()) {
			sides |= RectPart::Bottom;
		}
		specialLayerCache = Ui::Shadow::grab(_specialLayer, st::boxRoundShadow, sides);
	}
	auto layerCache = QPixmap();
	if (auto layer = currentLayer()) {
		layerCache = (anim::ExpressiveEnabled() && st::boxRadius > style::ConvertScale(8))
			? Ui::GrabWidget(layer)
			: Ui::Shadow::grab(layer, st::boxRoundShadow);
	}
	if (isAncestorOf(window()->focusWidget())) {
		setFocus();
	}
	if (_mainMenu) {
		removeBodyCache();
		if (isHidden()) {
			bodyCache = GrabBodyFromBackingStore(parentWidget());
		}
		mainMenuCache = Ui::Shadow::grab(_mainMenu, st::boxRoundShadow, RectPart::Right);
	}
	setAttribute(Qt::WA_OpaquePaintEvent, !bodyCache.isNull());
	updateLayerBoxes();
	_background->setCacheImages(std::move(bodyCache), std::move(mainMenuCache), std::move(specialLayerCache), std::move(layerCache));
}

void LayerStackWidget::closeLayer(not_null<LayerWidget*> layer) {
	const auto weak = base::make_weak(layer.get());
	if (Ui::InFocusChain(layer)) {
		setFocus();
	}
	if (!layer->setClosing()) {
		// This layer is already closing.
		return;
	} else if (!weak) {
		// setClosing() could've killed the layer.
		return;
	}

	if (layer == _specialLayer || layer == _mainMenu) {
		hideAll(anim::type::normal);
	} else if (layer == currentLayer()) {
		if (_layers.size() == 1) {
			hideCurrent(anim::type::normal);
		} else {
			const auto taken = std::move(_layers.back());
			_layers.pop_back();

			layer = currentLayer();
			layer->parentResized();
			if (!_background->animating()) {
				layer->show();
				showFinished();
			}
		}
	} else {
		for (auto i = _layers.begin(), e = _layers.end(); i != e; ++i) {
			if (layer == i->get()) {
				const auto taken = std::move(*i);
				_layers.erase(i);
				break;
			}
		}
	}
}

void LayerStackWidget::updateLayerBoxes() {
	const auto layerBox = [&] {
		if (const auto layer = currentLayer()) {
			return layer->geometry();
		}
		return QRect();
	}();
	const auto specialLayerBox = _specialLayer
		? _specialLayer->geometry()
		: QRect();
	_background->setLayerBoxes(specialLayerBox, layerBox);
	update();
}

void LayerStackWidget::finishAnimating() {
	_background->finishAnimating();
}

bool LayerStackWidget::canSetFocus() const {
	return (currentLayer() || _specialLayer || _mainMenu);
}

void LayerStackWidget::setInnerFocus() {
	if (_background->animating()) {
		setFocus();
	} else if (auto l = currentLayer()) {
		l->setInnerFocus();
	} else if (_specialLayer) {
		_specialLayer->setInnerFocus();
	} else if (_mainMenu) {
		_mainMenu->setInnerFocus();
	}
}

bool LayerStackWidget::contentOverlapped(const QRect &globalRect) {
	if (isHidden()) {
		return false;
	}
	if (_specialLayer && _specialLayer->overlaps(globalRect)) {
		return true;
	}
	if (auto layer = currentLayer()) {
		return layer->overlaps(globalRect);
	}
	return false;
}

template <typename SetupNew, typename ClearOld>
bool LayerStackWidget::prepareAnimation(
		SetupNew &&setupNewWidgets,
		ClearOld &&clearOldWidgets,
		Action action,
		anim::type animated,
		crl::time duration) {
	if (animated == anim::type::instant) {
		setupNewWidgets();
		clearOldWidgets();
		prepareForAnimation();
		_background->skipAnimation(action, duration);
	} else {
		setupNewWidgets();
		setCacheImages();
		const auto weak = base::make_weak(this);
		clearOldWidgets();
		if (weak) {
			prepareForAnimation();
			return true;
		}
	}
	return false;
}

template <typename SetupNew, typename ClearOld>
void LayerStackWidget::startAnimation(
		SetupNew &&setupNewWidgets,
		ClearOld &&clearOldWidgets,
		Action action,
		anim::type animated,
		crl::time duration) {
	const auto alive = prepareAnimation(
		std::forward<SetupNew>(setupNewWidgets),
		std::forward<ClearOld>(clearOldWidgets),
		action,
		animated,
		duration);
	if (alive) {
		_background->startAnimation(action, duration);
	}
}

void LayerStackWidget::resizeEvent(QResizeEvent *e) {
	const auto weak = base::make_weak(this);
	_background->setGeometry(rect());
	if (!weak) {
		return;
	}
	if (_specialLayer) {
		_specialLayer->parentResized();
		if (!weak) {
			return;
		}
	}
	if (const auto layer = currentLayer()) {
		layer->parentResized();
		if (!weak) {
			return;
		}
	}
	if (_mainMenu) {
		_mainMenu->parentResized();
		if (!weak) {
			return;
		}
	}
	updateLayerBoxes();
}

void LayerStackWidget::prepareForAnimation() {
	if (isHidden()) {
		show();
	}
	if (_mainMenu) {
		if (Ui::InFocusChain(_mainMenu)) {
			setFocus();
		}
		_mainMenu->hide();
	}
	if (_specialLayer) {
		if (Ui::InFocusChain(_specialLayer)) {
			setFocus();
		}
		_specialLayer->hide();
	}
	if (const auto layer = currentLayer()) {
		if (Ui::InFocusChain(layer)) {
			setFocus();
		}
		layer->hide();
	}
}

void LayerStackWidget::animationDone() {
	auto &integration = base::Integration::Instance();
	bool hidden = true;
	if (_mainMenu) {
		integration.setCrashAnnotation("ShowingWidget", u"MainMenu"_q);
		_mainMenu->show();
		hidden = false;
	}
	if (_specialLayer) {
		integration.setCrashAnnotation("ShowingWidget", u"SpecialLayer"_q);
		_specialLayer->show();
		hidden = false;
	}
	if (auto layer = currentLayer()) {
		integration.setCrashAnnotation("ShowingWidget", u"Box"_q);
		layer->show();
		hidden = false;
	}
	setAttribute(Qt::WA_OpaquePaintEvent, false);
	if (hidden) {
		_hideFinishStream.fire({});
	} else {
		integration.setCrashAnnotation("ShowingWidget", u"Finished"_q);
		showFinished();
		integration.setCrashAnnotation("ShowingWidget", QString());
	}
}

rpl::producer<> LayerStackWidget::hideFinishEvents() const {
	return _hideFinishStream.events();
}

void LayerStackWidget::showFinished() {
	fixOrder();
	sendFakeMouseEvent();
	updateLayerBoxes();
	if (_specialLayer) {
		_specialLayer->showFinished();
	}
	if (_mainMenu) {
		_mainMenu->showFinished();
	}
	if (auto layer = currentLayer()) {
		layer->showFinished();
	}
	if (canSetFocus()) {
		setInnerFocus();
	}
}

void LayerStackWidget::showSpecialLayer(
		object_ptr<LayerWidget> layer,
		anim::type animated) {
	startAnimation([&] {
		_specialLayer.destroy();
		_specialLayer = std::move(layer);
		initChildLayer(_specialLayer);
	}, [&] {
		_mainMenu.destroy();
	}, Action::ShowSpecialLayer, animated);
}

bool LayerStackWidget::showSectionInternal(
		not_null<::Window::SectionMemento*> memento,
		const ::Window::SectionShow &params) {
	if (_specialLayer) {
		return _specialLayer->showSectionInternal(memento, params);
	}
	return false;
}

void LayerStackWidget::hideSpecialLayer(anim::type animated) {
	startAnimation([] {}, [&] {
		clearSpecialLayer();
		_mainMenu.destroy();
	}, Action::HideSpecialLayer, animated);
}

void LayerStackWidget::showMainMenu(
		object_ptr<LayerWidget> layer,
		anim::type animated) {
	startAnimation([&] {
		_mainMenu = std::move(layer);
		initChildLayer(_mainMenu);
		_mainMenu->moveToLeft(0, 0);
	}, [&] {
		clearLayers();
		_specialLayer.destroy();
	}, Action::ShowMainMenu, animated);
}

void LayerStackWidget::showBox(
		object_ptr<BoxContent> box,
		LayerOptions options,
		anim::type animated) {
	showLayer(
		std::make_unique<BoxLayerWidget>(this, this, std::move(box)),
		options,
		animated);
}

void LayerStackWidget::showLayer(
		std::unique_ptr<LayerWidget> layer,
		LayerOptions options,
		anim::type animated) {
	if (options & LayerOption::KeepOther) {
		if (options & LayerOption::ShowAfterOther) {
			prependLayer(std::move(layer), animated);
		} else {
			appendLayer(std::move(layer), animated);
		}
	} else {
		replaceLayer(std::move(layer), animated);
	}
}

LayerWidget *LayerStackWidget::pushLayer(
		std::unique_ptr<LayerWidget> layer,
		anim::type animated) {
	const auto oldLayer = currentLayer();
	if (oldLayer) {
		if (Ui::InFocusChain(oldLayer)) {
			setFocus();
		}
		oldLayer->hide();
	}
	_layers.push_back(std::move(layer));
	const auto raw = _layers.back().get();
	initChildLayer(raw);

	if (_layers.size() > 1) {
		if (!_background->animating()) {
			raw->setVisible(true);
			showFinished();
		}
	} else {
		startAnimation([] {}, [&] {
			_mainMenu.destroy();
		}, Action::ShowLayer, animated);
	}

	updateBoxShown();
	return raw;
}

void LayerStackWidget::appendLayer(
		std::unique_ptr<LayerWidget> layer,
		anim::type animated) {
	pushLayer(std::move(layer), animated);
}

void LayerStackWidget::prependLayer(
		std::unique_ptr<LayerWidget> layer,
		anim::type animated) {
	if (_layers.empty()) {
		replaceLayer(std::move(layer), animated);
		return;
	}
	_layers.insert(
		begin(_layers),
		std::move(layer));
	const auto raw = _layers.front().get();
	raw->hide();
	initChildLayer(raw);
}

void LayerStackWidget::replaceLayer(
		std::unique_ptr<LayerWidget> layer,
		anim::type animated) {
	const auto pointer = pushLayer(std::move(layer), animated);
	const auto removeTill = ranges::find(
		_layers,
		pointer,
		&std::unique_ptr<LayerWidget>::get);
	_closingLayers.insert(
		end(_closingLayers),
		std::make_move_iterator(begin(_layers)),
		std::make_move_iterator(removeTill));
	_layers.erase(begin(_layers), removeTill);
	clearClosingLayers();
}

bool LayerStackWidget::takeToThirdSection() {
	return _specialLayer
		? _specialLayer->takeToThirdSection()
		: false;
}

void LayerStackWidget::clearLayers() {
	_closingLayers.insert(
		end(_closingLayers),
		std::make_move_iterator(begin(_layers)),
		std::make_move_iterator(end(_layers)));
	_layers.clear();
	updateBoxShown();
	clearClosingLayers();
}

void LayerStackWidget::clearClosingLayers() {
	const auto weak = base::make_weak(this);
	while (!_closingLayers.empty()) {
		const auto index = _closingLayers.size() - 1;
		const auto layer = _closingLayers.back().get();
		if (Ui::InFocusChain(layer)) {
			setFocus();
		}

		// This may destroy LayerStackWidget (by calling Ui::hideLayer).
		// So each time we check a weak pointer (if we are still alive).
		layer->setClosing();

		// setClosing() could destroy 'this' or could call clearLayers().
		if (weak && !_closingLayers.empty()) {
			// We could enqueue more closing layers, so we remove by index.
			Assert(index < _closingLayers.size());
			Assert(_closingLayers[index].get() == layer);
			_closingLayers.erase(begin(_closingLayers) + index);
		} else {
			// Everything was destroyed in clearLayers or ~LayerStackWidget.
			break;
		}
	}
}

void LayerStackWidget::clearSpecialLayer() {
	if (_specialLayer) {
		_specialLayer->setClosing();
		_specialLayer.destroy();
	}
}

void LayerStackWidget::initChildLayer(LayerWidget *layer) {
	layer->setParent(this);
	layer->setClosedCallback([=] { closeLayer(layer); });
	layer->setResizedCallback([=] { updateLayerBoxes(); });
	Ui::SendPendingMoveResizeEvents(layer);
	layer->parentResized();
}

void LayerStackWidget::fixOrder() {
	if (const auto layer = currentLayer()) {
		_background->raise();
		layer->raise();
	} else if (_specialLayer) {
		_specialLayer->raise();
	}
	if (_mainMenu) {
		_mainMenu->raise();
	}
}

void LayerStackWidget::sendFakeMouseEvent() {
	SendSynteticMouseEvent(this, QEvent::MouseMove, Qt::NoButton);
}

LayerStackWidget::~LayerStackWidget() {
	// Some layer destructors call back into LayerStackWidget.
	while (!_layers.empty() || !_closingLayers.empty()) {
		hideAll(anim::type::instant);
		clearClosingLayers();
	}
}

} // namespace Ui
