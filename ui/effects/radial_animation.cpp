// This file is part of Desktop App Toolkit,
// a set of libraries for developing nice desktop applications.
//
// For license and copyright information please follow this link:
// https://github.com/desktop-app/legal/blob/master/LEGAL
//
#include "ui/effects/radial_animation.h"

#include "ui/arc_angles.h"
#include "ui/effects/animation_value.h"
#include "ui/painter.h"
#include "ui/style/style_core.h"
#include "styles/style_widgets.h"

#include <QtGui/QPainterPath>

#include <algorithm>
#include <cmath>

namespace Ui {
namespace {

constexpr auto kFullArcLength = arc::kFullLength;

[[nodiscard]] float64 EvalM3EShapeRadius(int shapeIdx, float64 theta) {
	switch (shapeIdx % 6) {
	case 0: // Soft-burst (8 lobes)
		return 0.80 + 0.20 * std::cos(8.0 * theta);
	case 1: // Cookie-6
		return 0.85 + 0.15 * std::cos(6.0 * theta);
	case 2: // Clover-4
		return 0.78 + 0.22 * std::cos(4.0 * theta);
	case 3: // Rounded 6-star
		return 0.86 + 0.14 * std::cos(6.0 * theta + M_PI / 6.0);
	case 4: // Sun-8
		return 0.82 + 0.18 * std::cos(8.0 * theta + M_PI / 8.0);
	default: // Squircle
		return 0.90 + 0.10 * std::cos(4.0 * theta + M_PI_4);
	}
}

void DrawWavyCircularProgress(
		QPainter &p,
		const QRectF &inner,
		float64 thickness,
		const QColor &color,
		int arcFrom16,
		int arcLen16) {
	const auto cx = inner.center().x();
	const auto cy = inner.center().y();
	const auto rawR = std::min(inner.width(), inner.height()) / 2.0;
	if (rawR <= 1.0) {
		return;
	}
	const auto maxAmp = std::min(float64(style::ConvertScale(1.4)), rawR * 0.095);
	const auto inset = maxAmp + thickness * 0.55;
	const auto baseR = std::max(2.0, rawR - inset);
	const auto trackRect = inner.marginsRemoved(QMarginsF(inset, inset, inset, inset));

	const auto startRad = -(float64(arcFrom16) / 16.0) * M_PI / 180.0;
	const auto sweepRad = -(float64(arcLen16) / 16.0) * M_PI / 180.0;
	const auto absSweep = std::abs(sweepRad);

	PainterHighQualityEnabler hq(p);

	// Dimmed inactive track arc with 4dp angular gap on each end.
	const auto gapRad = std::min(
		M_PI / 5.0,
		(float64(style::ConvertScale(4)) + thickness) / std::max(baseR, 1.0));
	const auto remAngle = 2.0 * M_PI - absSweep - 2.0 * gapRad;
	if (remAngle > 0.12 && absSweep > 0.01) {
		auto trackColor = color;
		trackColor.setAlphaF(color.alphaF() * 0.28);
		auto trackPen = QPen(trackColor, thickness, Qt::SolidLine, Qt::RoundCap);
		p.setPen(trackPen);
		p.setBrush(Qt::NoBrush);
		const auto gap16 = int(std::lround((gapRad * 180.0 / M_PI) * 16.0));
		const auto sign = (arcLen16 >= 0) ? 1 : -1;
		const auto trackFrom = arcFrom16 + arcLen16 + sign * gap16;
		const auto trackLen = sign * int(std::lround((remAngle * 180.0 / M_PI) * 16.0));
		p.drawArc(trackRect, trackFrom, trackLen);
	}

	// Active wavy arc.
	const auto wavelength = std::max(float64(style::ConvertScale(14)), 10.0);
	const auto waves = std::max(4.0, std::round((2.0 * M_PI * baseR) / wavelength));
	static const auto kPhaseOrigin = crl::now();
	const auto phase = std::fmod(
		(float64(crl::now() - kPhaseOrigin) / 1000.0) * 3.8,
		2.0 * M_PI);
	const auto steps = std::clamp(int(std::ceil(absSweep * 24.0)), 16, 120);

	QPainterPath path;
	for (auto i = 0; i <= steps; ++i) {
		const auto t = float64(i) / float64(steps);
		const auto angle = startRad + sweepRad * t;
		const auto edgeFade = std::sin(std::clamp(t / 0.12, 0.0, 1.0) * M_PI_2)
			* std::sin(std::clamp((1.0 - t) / 0.12, 0.0, 1.0) * M_PI_2);
		const auto r = baseR + maxAmp * edgeFade * std::sin(waves * angle + phase);
		const auto pt = QPointF(cx + r * std::cos(angle), cy + r * std::sin(angle));
		if (i == 0) {
			path.moveTo(pt);
		} else {
			path.lineTo(pt);
		}
	}

	auto activePen = QPen(color, thickness, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
	p.setPen(activePen);
	p.setBrush(Qt::NoBrush);
	p.drawPath(path);
}

void DrawMorphingLoadingIndicator(
		QPainter &p,
		const QRectF &rect,
		const QColor &color) {
	const auto cx = rect.center().x();
	const auto cy = rect.center().y();
	const auto outerR = std::min(rect.width(), rect.height()) / 2.0;
	if (outerR <= 1.0) {
		return;
	}

	PainterHighQualityEnabler hq(p);

	auto containerColor = color;
	containerColor.setAlphaF(color.alphaF() * 0.14);
	p.setPen(Qt::NoPen);
	p.setBrush(containerColor);
	p.drawEllipse(QPointF(cx, cy), outerR, outerR);

	constexpr auto kStepMs = 750.0;
	constexpr auto kCycleMs = crl::time(90000);
	const auto now = crl::now();
	const auto tMs = float64(((now % kCycleMs) + kCycleMs) % kCycleMs);
	const auto step = int(tMs / kStepMs);
	const auto rawT = std::fmod(tMs, kStepMs) / kStepMs;
	const auto morphT = std::clamp(anim::sineInOut(1.0, rawT), 0.0, 1.0);
	const auto shapeA = step % 6;
	const auto shapeB = (step + 1) % 6;
	const auto rotRad = ((tMs / 1000.0) * 52.0 + (step + morphT) * 60.0) * M_PI / 180.0;
	const auto shapeScale = outerR * 0.68;

	constexpr auto kSamples = 64;
	QPainterPath path;
	for (auto i = 0; i < kSamples; ++i) {
		const auto theta = (2.0 * M_PI * float64(i)) / float64(kSamples);
		const auto rA = EvalM3EShapeRadius(shapeA, theta);
		const auto rB = EvalM3EShapeRadius(shapeB, theta);
		const auto r = (rA + (rB - rA) * morphT) * shapeScale;
		const auto a = theta + rotRad;
		const auto pt = QPointF(cx + r * std::cos(a), cy + r * std::sin(a));
		if (i == 0) {
			path.moveTo(pt);
		} else {
			path.lineTo(pt);
		}
	}
	path.closeSubpath();

	p.setBrush(color);
	p.drawPath(path);
}

} // namespace

const int RadialState::kFull = kFullArcLength;

void RadialAnimation::start(float64 prg) {
	_firstStart = _lastStart = _lastTime = crl::now();
	const auto safe = std::max(prg, 0.0001) * arc::kAlmostFullLength;
	const auto iprg = int(base::SafeRound(safe));
	const auto strict = prg * arc::kAlmostFullLength;
	const auto iprgstrict = int(base::SafeRound(strict));
	_arcEnd = anim::value(iprgstrict, iprg);
	_animation.start();
}

bool RadialAnimation::update(float64 prg, bool finished, crl::time ms) {
	const auto safe = std::max(prg, 0.0001) * arc::kAlmostFullLength;
	const auto iprg = int(base::SafeRound(safe));
	const auto result = (iprg != int(base::SafeRound(_arcEnd.to())))
		|| (_finished != finished);
	if (_finished != finished) {
		_arcEnd.start(iprg);
		_finished = finished;
		_lastStart = _lastTime;
	} else if (result) {
		_arcEnd.start(iprg);
		_lastStart = _lastTime;
	}
	_lastTime = ms;

	const auto dt = float64(ms - _lastStart);
	const auto fulldt = float64(ms - _firstStart);
	const auto opacitydt = _finished
		? (_lastStart - _firstStart)
		: fulldt;
	_opacity = std::min(opacitydt / st::radialDuration, 1.);
	if (anim::Disabled()) {
		_arcEnd.update(1., anim::linear);
		if (finished) {
			stop();
		}
	} else if (!finished) {
		_arcEnd.update(1. - (st::radialDuration / (st::radialDuration + dt)), anim::linear);
	} else if (dt >= st::radialDuration) {
		_arcEnd.update(1., anim::linear);
		stop();
	} else {
		auto r = dt / st::radialDuration;
		_arcEnd.update(r, anim::linear);
		_opacity *= 1 - r;
	}
	auto fromstart = fulldt / st::radialPeriod;
	_arcStart.update(fromstart - std::floor(fromstart), anim::linear);
	return result;
}

void RadialAnimation::stop() {
	_firstStart = _lastStart = _lastTime = 0;
	_arcEnd = anim::value();
	_animation.stop();
}

void RadialAnimation::draw(
		QPainter &p,
		const QRectF &inner,
		float64 thickness,
		style::color color) const {
	const auto state = computeState();

	auto o = p.opacity();
	p.setOpacity(o * state.shown);

	auto pen = color->p;
	auto was = p.pen();
	if (anim::ExpressiveEnabled()
		&& !anim::Disabled()
		&& std::min(inner.width(), inner.height()) >= style::ConvertScale(20)) {
		DrawWavyCircularProgress(
			p,
			inner,
			thickness,
			color->c,
			state.arcFrom,
			state.arcLength);
	} else {
		pen.setWidthF(thickness);
		pen.setCapStyle(Qt::RoundCap);
		p.setPen(pen);

		{
			PainterHighQualityEnabler hq(p);
			p.drawArc(inner, state.arcFrom, state.arcLength);
		}
	}

	p.setPen(was);
	p.setOpacity(o);
}

RadialState RadialAnimation::computeState() const {
	auto length = arc::kMinLength + int(base::SafeRound(_arcEnd.current()));
	auto from = arc::kQuarterLength
		- length
		- (anim::Disabled() ? 0 : int(base::SafeRound(_arcStart.current())));
	if (style::RightToLeft()) {
		from = arc::kQuarterLength - (from - arc::kQuarterLength) - length;
		if (from < 0) from += arc::kFullLength;
	}
	return { _opacity, from, length };
}

void InfiniteRadialAnimation::init() {
	anim::Disables() | rpl::filter([=] {
		return animating();
	}) | rpl::on_next([=](bool disabled) {
		if (!disabled && !_animation.animating()) {
			_animation.start();
		} else if (disabled && _animation.animating()) {
			_animation.stop();
		}
	}, _lifetime);
}

void InfiniteRadialAnimation::start(crl::time skip) {
	if (!animating()) {
		const auto now = crl::now();
		_workStarted = std::max(now + _st.sineDuration - skip, crl::time(1));
		_workFinished = 0;
		_fade = {};
	}
	if (!anim::Disabled() && !_animation.animating()) {
		_animation.start();
	}
}

void InfiniteRadialAnimation::stop(anim::type animated) {
	const auto now = crl::now();
	_fade = {};
	if (anim::Disabled() || animated == anim::type::instant) {
		_workFinished = now;
	}
	if (!_workFinished) {
		const auto zero = _workStarted - _st.sineDuration;
		const auto index = (now - zero + _st.sinePeriod - _st.sineShift)
			/ _st.sinePeriod;
		_workFinished = zero
			+ _st.sineShift
			+ (index * _st.sinePeriod)
			+ _st.sineDuration;
	} else if (_workFinished <= now) {
		_animation.stop();
	}
}

void InfiniteRadialAnimation::stopWithFade() {
	if (!animating() || _fade.started) {
		return;
	}
	const auto state = computeState();
	_fade.started = crl::now();
	_fade.fromLength = state.arcLength;
	_fade.fromPosition = state.arcFrom;
	_workFinished = 0;
	if (!anim::Disabled() && !_animation.animating()) {
		_animation.start();
	}
}

void InfiniteRadialAnimation::draw(
		QPainter &p,
		QPoint position,
		int outerWidth) {
	Draw(
		p,
		computeState(),
		position,
		_st.size,
		outerWidth,
		_st.color,
		_st.thickness);
}

void InfiniteRadialAnimation::draw(
		QPainter &p,
		QPoint position,
		QSize size,
		int outerWidth) {
	Draw(
		p,
		computeState(),
		position,
		size,
		outerWidth,
		_st.color,
		_st.thickness);
}

void InfiniteRadialAnimation::Draw(
		QPainter &p,
		const RadialState &state,
		QPoint position,
		QSize size,
		int outerWidth,
		QPen pen,
		int thickness) {
	auto o = p.opacity();
	p.setOpacity(o * state.shown);

	const auto rect = style::rtlrect(
		position.x(),
		position.y(),
		size.width(),
		size.height(),
		outerWidth);
	const auto was = p.pen();
	const auto brush = p.brush();
	if (anim::Disabled()) {
		anim::DrawStaticLoading(p, rect, thickness, pen);
	} else if (anim::ExpressiveEnabled()) {
		if (std::min(size.width(), size.height()) >= style::ConvertScale(20)) {
			DrawMorphingLoadingIndicator(p, QRectF(rect), pen.color());
		} else {
			DrawWavyCircularProgress(
				p,
				QRectF(rect),
				float64(thickness),
				pen.color(),
				state.arcFrom,
				state.arcLength);
		}
	} else {
		pen.setWidth(thickness);
		pen.setCapStyle(Qt::RoundCap);
		p.setPen(pen);

		{
			PainterHighQualityEnabler hq(p);
			p.drawArc(
				rect,
				state.arcFrom,
				state.arcLength);
		}
	}
	p.setPen(was);
	p.setBrush(brush);
	p.setOpacity(o);
}

RadialState InfiniteRadialAnimation::computeState() {
	const auto now = crl::now();
	const auto linear = kFullArcLength
		- int(((now * kFullArcLength) / _st.linearPeriod) % kFullArcLength);

	if (_fade.started) {
		const auto fadeDuration = _st.sineDuration;
		const auto elapsed = now - _fade.started;
		if (elapsed >= fadeDuration) {
			_animation.stop();
			return { 0., _fade.fromPosition, 0 };
		}
		const auto progress = elapsed / float64(fadeDuration);
		const auto length = anim::interpolate(
			_fade.fromLength,
			0,
			anim::easeOutQuint(1., progress));
		return { 1. - progress, _fade.fromPosition, length };
	}

	if (!animating()) {
		const auto shown = 0.;
		_animation.stop();
		return {
			shown,
			linear,
			kFullArcLength };
	}
	if (anim::Disabled()) {
		return { 1., 0, kFullArcLength };
	}
	const auto min = int(base::SafeRound(kFullArcLength * _st.arcMin));
	const auto max = int(base::SafeRound(kFullArcLength * _st.arcMax));
	if (now <= _workStarted) {
		// zero .. _workStarted
		const auto zero = _workStarted - _st.sineDuration;
		const auto shown = (now - zero) / float64(_st.sineDuration);
		const auto length = anim::interpolate(
			kFullArcLength,
			min,
			anim::sineInOut(1., std::clamp(shown, 0., 1.)));
		return {
			shown,
			linear,
			length };
	} else if (!_workFinished || now <= _workFinished - _st.sineDuration) {
		// _workStared .. _workFinished - _st.sineDuration
		const auto shown = 1.;
		const auto cycles = (now - _workStarted) / _st.sinePeriod;
		const auto relative = (now - _workStarted) % _st.sinePeriod;
		const auto smallDuration = _st.sineShift - _st.sineDuration;
		const auto basic = int((linear
			+ min
			+ (cycles * (kFullArcLength + min - max))) % kFullArcLength);
		if (relative <= smallDuration) {
			// localZero .. growStart
			return {
				shown,
				basic - min,
				min };
		} else if (relative <= smallDuration + _st.sineDuration) {
			// growStart .. growEnd
			const auto growLinear = (relative - smallDuration) /
				float64(_st.sineDuration);
			const auto growProgress = anim::sineInOut(1., growLinear);
			const auto length = anim::interpolate(min, max, growProgress);
			return {
				shown,
				basic - length,
				length };
		} else if (relative <= _st.sinePeriod - _st.sineDuration) {
			// growEnd .. shrinkStart
			return {
				shown,
				basic - max,
				max };
		} else {
			// shrinkStart .. shrinkEnd
			const auto shrinkLinear = (relative
				- (_st.sinePeriod - _st.sineDuration))
					/ float64(_st.sineDuration);
			const auto shrinkProgress = anim::sineInOut(1., shrinkLinear);
			const auto shrink = anim::interpolate(
				0,
				max - min,
				shrinkProgress);
			return {
				shown,
				basic - max,
				max - shrink }; // interpolate(max, min, shrinkProgress)
		}
	} else {
		// _workFinished - _st.sineDuration .. _workFinished
		const auto hidden = (now - (_workFinished - _st.sineDuration))
			/ float64(_st.sineDuration);
		const auto cycles = (_workFinished - _workStarted) / _st.sinePeriod;
		const auto basic = int((linear
			+ min
			+ cycles * (kFullArcLength + min - max)) % kFullArcLength);
		const auto length = anim::interpolate(
			min,
			kFullArcLength,
			anim::sineInOut(1., std::clamp(hidden, 0., 1.)));
		return {
			1. - hidden,
			basic - length,
			length };
	}
	//const auto frontPeriods = time / st.sinePeriod;
	//const auto frontCurrent = time % st.sinePeriod;
	//const auto frontProgress = anim::sineInOut(
	//	st.arcMax - st.arcMin,
	//	std::min(frontCurrent, crl::time(st.sineDuration))
	//	/ float64(st.sineDuration));
	//const auto backTime = std::max(time - st.sineShift, 0LL);
	//const auto backPeriods = backTime / st.sinePeriod;
	//const auto backCurrent = backTime % st.sinePeriod;
	//const auto backProgress = anim::sineInOut(
	//	st.arcMax - st.arcMin,
	//	std::min(backCurrent, crl::time(st.sineDuration))
	//	/ float64(st.sineDuration));
	//const auto front = linear + base::SafeRound((st.arcMin + frontProgress + frontPeriods * (st.arcMax - st.arcMin)) * kFullArcLength);
	//const auto from = linear + base::SafeRound((backProgress + backPeriods * (st.arcMax - st.arcMin)) * kFullArcLength);
	//const auto length = (front - from);

	//return {
	//	_opacity,
	//	from,
	//	length
	//};
}

} // namespace Ui
