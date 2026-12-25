// This file is part of Desktop App Toolkit,
// a set of libraries for developing nice desktop applications.
//
// For license and copyright information please follow this link:
// https://github.com/desktop-app/legal/blob/master/LEGAL
//
#include "ui/effects/animation_value.h"

#include "ui/painter.h"

#include <QtCore/QtMath> // M_PI

#include <algorithm>
#include <atomic>
#include <cmath>

namespace anim {
namespace {

rpl::variable<bool> AnimationsDisabled = false;
int SlowMultiplierMinusOne/* = 0*/;
std::atomic<bool> ExpressiveMotionEnabledFlag = true;

[[nodiscard]] float64 EvalCubicBezier(
		float64 x1,
		float64 y1,
		float64 x2,
		float64 y2,
		float64 x) {
	if (x <= 0.0) {
		return 0.0;
	}
	if (x >= 1.0) {
		return 1.0;
	}
	const auto cx = 3.0 * x1;
	const auto bx = 3.0 * (x2 - x1) - cx;
	const auto ax = 1.0 - cx - bx;

	const auto cy = 3.0 * y1;
	const auto by = 3.0 * (y2 - y1) - cy;
	const auto ay = 1.0 - cy - by;

	auto sampleX = [&](float64 u) {
		return ((ax * u + bx) * u + cx) * u;
	};
	auto sampleDX = [&](float64 u) {
		return (3.0 * ax * u + 2.0 * bx) * u + cx;
	};

	auto u = x;
	for (int i = 0; i < 8; ++i) {
		const auto err = sampleX(u) - x;
		if (std::abs(err) < 1e-6) {
			return ((ay * u + by) * u + cy) * u;
		}
		const auto dx = sampleDX(u);
		if (std::abs(dx) < 1e-6) {
			break;
		}
		u = std::clamp(u - err / dx, 0.0, 1.0);
	}

	auto lo = 0.0;
	auto hi = 1.0;
	u = x;
	for (int i = 0; i < 24; ++i) {
		const auto val = sampleX(u);
		if (std::abs(val - x) < 1e-6) {
			break;
		}
		if (x > val) {
			lo = u;
		} else {
			hi = u;
		}
		u = 0.5 * (lo + hi);
	}
	return ((ay * u + by) * u + cy) * u;
}

[[nodiscard]] float64 EvalSpring(
		float64 stiffness,
		float64 dampingRatio,
		float64 dt) {
	if (dt <= 0.0) {
		return 0.0;
	}
	if (dt >= 1.0) {
		return 1.0;
	}
	// Map normalized [0, 1] progress to physical spring settle time
	// where envelope e^(-dampingRatio * wn * T) reaches ~0.004.
	const auto wn = std::sqrt(stiffness);
	const auto zeta = std::clamp(dampingRatio, 0.1, 0.99);
	const auto settleTime = -std::log(0.004) / (zeta * wn);
	const auto t = dt * settleTime;
	const auto za = zeta * wn;
	const auto wd = wn * std::sqrt(1.0 - zeta * zeta);
	const auto env = std::exp(-za * t);
	const auto raw = 1.0 - env * (std::cos(wd * t) + (za / wd) * std::sin(wd * t));
	// Smoothly blend to exact 1.0 over the final 8% so f(1) == 1 without a step.
	if (dt > 0.92) {
		const auto tail = (dt - 0.92) / 0.08;
		return raw * (1.0 - tail) + tail;
	}
	return raw;
}

} // namespace

transition linear = [](const float64 &delta, const float64 &dt) {
	Expects(!std::isnan(delta));
	Expects(!std::isnan(dt));

	const auto result = delta * dt;

	Ensures(!std::isnan(result));
	return result;
};

transition sineInOut = [](const float64 &delta, const float64 &dt) {
	Expects(!std::isnan(delta));
	Expects(!std::isnan(dt));

	const auto result = -(delta / 2) * (cos(M_PI * dt) - 1);

	Ensures(!std::isnan(result));
	return result;
};

transition halfSine = [](const float64 &delta, const float64 &dt) {
	Expects(!std::isnan(delta));
	Expects(!std::isnan(dt));

	const auto result = delta * sin(M_PI * dt / 2);

	Ensures(!std::isnan(result));
	return result;
};

transition easeOutBack = [](const float64 &delta, const float64 &dt) {
	Expects(!std::isnan(delta));
	Expects(!std::isnan(dt));

	static constexpr auto s = 1.70158;

	const auto t = dt - 1;
	Assert(!std::isnan(t));
	const auto result = delta * (t * t * ((s + 1) * t + s) + 1);

	Ensures(!std::isnan(result));
	return result;
};

transition easeInCirc = [](const float64 &delta, const float64 &dt) {
	Expects(!std::isnan(delta));
	Expects(!std::isnan(dt));

	const auto result = -delta * (sqrt(1 - dt * dt) - 1);

	Ensures(!std::isnan(result));
	return result;
};

transition easeOutCirc = [](const float64 &delta, const float64 &dt) {
	Expects(!std::isnan(delta));
	Expects(!std::isnan(dt));

	const auto t = dt - 1;
	Assert(!std::isnan(t));
	const auto result = delta * sqrt(1 - t * t);

	Ensures(!std::isnan(result));
	return result;
};

transition easeInCubic = [](const float64 &delta, const float64 &dt) {
	const auto result = delta * dt * dt * dt;

	Ensures(!std::isnan(result));
	return result;
};

transition easeOutCubic = [](const float64 &delta, const float64 &dt) {
	Expects(!std::isnan(delta));
	Expects(!std::isnan(dt));

	const auto t = dt - 1;
	Assert(!std::isnan(t));
	const auto result = delta * (t * t * t + 1);

	Ensures(!std::isnan(result));
	return result;
};

transition easeInQuint = [](const float64 &delta, const float64 &dt) {
	Expects(!std::isnan(delta));
	Expects(!std::isnan(dt));

	const auto t2 = dt * dt;
	Assert(!std::isnan(t2));
	const auto result = delta * t2 * t2 * dt;

	Ensures(!std::isnan(result));
	return result;
};

transition easeOutQuint = [](const float64 &delta, const float64 &dt) {
	Expects(!std::isnan(delta));
	Expects(!std::isnan(dt));

	const auto t = dt - 1, t2 = t * t;
	Assert(!std::isnan(t));
	Assert(!std::isnan(t2));
	const auto result = delta * (t2 * t2 * t + 1);

	Ensures(!std::isnan(result));
	return result;
};

float64 expressiveSpatial(const float64 &delta, const float64 &dt) {
	Expects(!std::isnan(delta));
	Expects(!std::isnan(dt));

	if (!ExpressiveMotionEnabled()) {
		return sineInOut(delta, dt);
	}
	// M3 Expressive Default/Fast Spatial spring: crisp with ~4% organic overshoot.
	const auto result = delta * EvalSpring(320.0, 0.72, dt);

	Ensures(!std::isnan(result));
	return result;
}

float64 expressiveEffects(const float64 &delta, const float64 &dt) {
	Expects(!std::isnan(delta));
	Expects(!std::isnan(dt));

	if (!ExpressiveMotionEnabled()) {
		return easeOutCubic(delta, dt);
	}
	const auto result = delta * EvalCubicBezier(0.31, 0.94, 0.34, 1.0, dt);

	Ensures(!std::isnan(result));
	return result;
}

float64 emphasizedDecelerate(const float64 &delta, const float64 &dt) {
	Expects(!std::isnan(delta));
	Expects(!std::isnan(dt));

	if (!ExpressiveMotionEnabled()) {
		return easeOutCubic(delta, dt);
	}
	const auto result = delta * EvalCubicBezier(0.05, 0.70, 0.10, 1.0, dt);

	Ensures(!std::isnan(result));
	return result;
}

float64 expressiveBounce(const float64 &delta, const float64 &dt) {
	Expects(!std::isnan(delta));
	Expects(!std::isnan(dt));

	if (!ExpressiveMotionEnabled()) {
		return sineInOut(delta, dt);
	}
	// M3 Expressive playful spring: ~11% overshoot for hero/logo/active pills.
	const auto result = delta * EvalSpring(280.0, 0.58, dt);

	Ensures(!std::isnan(result));
	return result;
}

void SetExpressiveMotionEnabled(bool enabled) {
	ExpressiveMotionEnabledFlag.store(enabled, std::memory_order_relaxed);
}

bool ExpressiveMotionEnabled() {
	return ExpressiveMotionEnabledFlag.load(std::memory_order_relaxed);
}

void SetExpressiveEnabled(bool enabled) {
	SetExpressiveMotionEnabled(enabled);
}

bool ExpressiveEnabled() {
	return true;
}

rpl::producer<bool> Disables() {
	return AnimationsDisabled.value();
};

bool Disabled() {
	return AnimationsDisabled.current();
}

void SetDisabled(bool disabled) {
	AnimationsDisabled = disabled;
}

int SlowMultiplier() {
	return (SlowMultiplierMinusOne + 1);
}

void SetSlowMultiplier(int multiplier) {
	Expects(multiplier > 0);

	SlowMultiplierMinusOne = multiplier - 1;
}

void DrawStaticLoading(
		QPainter &p,
		QRectF rect,
		float64 stroke,
		QPen pen,
		QBrush brush) {
	PainterHighQualityEnabler hq(p);

	p.setBrush(brush);
	pen.setWidthF(stroke);
	pen.setCapStyle(Qt::RoundCap);
	pen.setJoinStyle(Qt::RoundJoin);
	p.setPen(pen);
	p.drawEllipse(rect);

	const auto center = rect.center();
	const auto first = QPointF(center.x(), rect.y() + 1.5 * stroke);
	const auto delta = center.y() - first.y();
	const auto second = QPointF(center.x() + delta * 2 / 3., center.y());
	if (delta > 0) {
		QPainterPath path;
		path.moveTo(first);
		path.lineTo(center);
		path.lineTo(second);
		p.drawPath(path);
	}
}

} // anim
