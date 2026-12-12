// This file is part of Desktop App Toolkit,
// a set of libraries for developing nice desktop applications.
//
// For license and copyright information please follow this link:
// https://github.com/desktop-app/legal/blob/master/LEGAL
//
#include "ui/widgets/fields/masked_input_field.h"

#include "base/qt/qt_common_adapters.h"
#include "ui/effects/animation_value.h"
#include "ui/effects/animations.h"
#include "ui/painter.h"
#include "ui/widgets/popup_menu.h"
#include "ui/integration.h"
#include "styles/palette.h"
#include "styles/style_widgets.h"

#include <QtWidgets/QCommonStyle>
#include <QtWidgets/QApplication>
#include <QtGui/QClipboard>
#include <QtGui/QFontMetricsF>
#include <QtGui/QInputMethodEvent>
#include <QtGui/QKeyEvent>

#include <algorithm>
#include <cmath>

namespace Ui {
namespace {

class InputStyle final : public QCommonStyle {
public:
	InputStyle() {
		setParent(QCoreApplication::instance());
	}

	void drawPrimitive(
		PrimitiveElement element,
		const QStyleOption *option,
		QPainter *painter,
		const QWidget *widget = nullptr) const override {
	}

	int pixelMetric(
			PixelMetric metric,
			const QStyleOption *option = nullptr,
			const QWidget *widget = nullptr) const override {
		if (metric == PM_TextCursorWidth && anim::ExpressiveEnabled()) {
			return 0;
		}
		return QCommonStyle::pixelMetric(metric, option, widget);
	}

	static InputStyle *instance() {
		if (!_instance) {
			if (!QGuiApplication::instance()) {
				return nullptr;
			}
			_instance = new InputStyle();
		}
		return _instance;
	}

	~InputStyle() {
		_instance = nullptr;
	}

private:
	static InputStyle *_instance;

};

InputStyle *InputStyle::_instance = nullptr;

class MaskedTextMotion final {
public:
	MaskedTextMotion(
		not_null<MaskedInputField*> field,
		const style::InputField &st,
		Fn<QRectF()> cursorRectFn);
	~MaskedTextMotion();

	void setFocused(bool focused);
	void setWindowActive(bool active);
	void syncCaret(bool snap);
	void onSelectionChanged();
	void beforeKey(not_null<QKeyEvent*> e);
	void afterKey(not_null<QKeyEvent*> e);
	void paint();

private:
	struct InsertPulse {
		QRectF rect;
		crl::time startMs = 0;
		float64 durationMs = 160.;
		bool isPaste = false;
	};
	struct DeleteGhost {
		QRectF rect;
		QString text;
		crl::time startMs = 0;
		float64 durationMs = 175.;
		bool isBulk = false;
	};
	struct SelectionPulse {
		QRectF rect;
		crl::time startMs = 0;
		float64 durationMs = 220.;
	};
	struct PendingKey {
		QString display;
		QRectF cursorRect;
		int selStart = 0;
		int selEnd = 0;
		int cursorPos = 0;
		bool hadSelection = false;
		bool valid = false;
	};

	bool onTick(crl::time now);
	void ensureAnimating();
	[[nodiscard]] QRectF currentCaretRect() const;
	[[nodiscard]] QRect caretDirtyRect() const;

	const not_null<MaskedInputField*> _field;
	const style::InputField &_st;
	const Fn<QRectF()> _cursorRectFn;
	Ui::Animations::Basic _animation;

	QRectF _caretCur;
	QRectF _caretTarget;
	QRectF _caretLastPaint;
	crl::time _lastTickMs = 0;
	crl::time _caretMoveMs = 0;
	crl::time _caretTapMs = 0;
	int _lastSelStart = 0;
	int _lastSelEnd = 0;
	bool _caretValid = false;
	bool _focused = false;
	bool _windowActive = true;

	PendingKey _pending;
	std::vector<InsertPulse> _insertPulses;
	std::vector<DeleteGhost> _deleteGhosts;
	std::vector<SelectionPulse> _selectionPulses;

};

[[nodiscard]] base::flat_map<const MaskedInputField*, MaskedTextMotion*> &MaskedMotionMap() {
	static base::flat_map<const MaskedInputField*, MaskedTextMotion*> map;
	return map;
}

[[nodiscard]] MaskedTextMotion *FindMaskedTextMotion(const MaskedInputField *field) {
	const auto &map = MaskedMotionMap();
	const auto i = map.find(field);
	return (i != end(map)) ? i->second : nullptr;
}

void InitMaskedTextMotion(
		not_null<MaskedInputField*> field,
		const style::InputField &st,
		Fn<QRectF()> cursorRectFn) {
	const auto motion = field->lifetime().make_state<MaskedTextMotion>(
		field,
		st,
		std::move(cursorRectFn));
	MaskedMotionMap().emplace(field.get(), motion);
}

MaskedTextMotion::MaskedTextMotion(
	not_null<MaskedInputField*> field,
	const style::InputField &st,
	Fn<QRectF()> cursorRectFn)
: _field(field)
, _st(st)
, _cursorRectFn(std::move(cursorRectFn))
, _animation([=](crl::time now) { return onTick(now); }) {
	syncCaret(true);
}

MaskedTextMotion::~MaskedTextMotion() {
	MaskedMotionMap().remove(_field.get());
}

void MaskedTextMotion::setFocused(bool focused) {
	if (_focused == focused) {
		return;
	}
	_focused = focused;
	if (_focused) {
		_caretMoveMs = crl::now();
		syncCaret(true);
		ensureAnimating();
	}
	_field->update();
}

void MaskedTextMotion::setWindowActive(bool active) {
	if (_windowActive == active) {
		return;
	}
	_windowActive = active;
	if (_windowActive && _focused) {
		_caretMoveMs = crl::now();
		ensureAnimating();
	}
	_field->update();
}

QRectF MaskedTextMotion::currentCaretRect() const {
	auto r = _cursorRectFn();
	if (r.height() <= 1.) {
		r.setHeight(float64(_st.style.font->height));
	}
	r.setWidth(std::max(1.5, float64(style::ConvertScaleExact(2.0))));
	return r;
}

QRect MaskedTextMotion::caretDirtyRect() const {
	const auto padX = style::ConvertScale(14);
	const auto padY = style::ConvertScale(6);
	return _caretCur.united(_caretTarget).united(_caretLastPaint)
		.toAlignedRect()
		.adjusted(-padX, -padY, padX, padY)
		.intersected(_field->rect());
}

void MaskedTextMotion::syncCaret(bool snap) {
	if (!anim::ExpressiveEnabled()) {
		return;
	}
	const auto next = currentCaretRect();
	if (!_caretValid || snap) {
		_caretCur = next;
		_caretTarget = next;
		_caretValid = true;
	} else if (next != _caretTarget) {
		_caretTarget = next;
		_caretMoveMs = crl::now();
		ensureAnimating();
	}
}

void MaskedTextMotion::ensureAnimating() {
	if (!_animation.animating()) {
		_lastTickMs = 0;
		_animation.start();
	}
}

void MaskedTextMotion::onSelectionChanged() {
	if (!anim::ExpressiveEnabled() || !_focused) {
		return;
	}
	const auto start = _field->selectionStart();
	const auto end = start + _field->selectionLength();
	const auto len = end - start;
	const auto prevLen = _lastSelEnd - _lastSelStart;
	if (len >= 4 && (start != _lastSelStart || end != _lastSelEnd) && (len - prevLen >= 4)) {
		const auto disp = _field->displayText();
		const auto sel = disp.mid(start, std::min(180, len));
		const auto fm = QFontMetricsF(_field->font());
		const auto w = std::max(float64(style::ConvertScale(8)), fm.horizontalAdvance(sel));
		const auto cr = currentCaretRect();
		const auto contents = QRectF(_field->contentsRect());
		const auto cPos = _field->cursorPosition();
		const auto rawX = (cPos >= end) ? (cr.x() - w) : cr.x();
		const auto rect = QRectF(rawX, cr.y(), w, cr.height()).intersected(contents);
		if (!rect.isEmpty()) {
			if (_selectionPulses.size() >= 6) {
				_selectionPulses.erase(_selectionPulses.begin());
			}
			_selectionPulses.push_back({ rect, crl::now(), 220. });
			ensureAnimating();
			_field->update();
		}
	}
	_lastSelStart = start;
	_lastSelEnd = end;
	syncCaret(false);
}

void MaskedTextMotion::beforeKey(not_null<QKeyEvent*> e) {
	_pending.valid = false;
	if (!anim::ExpressiveEnabled() || !_focused || _field->isReadOnly()) {
		return;
	}
	_pending.display = _field->displayText();
	_pending.cursorRect = currentCaretRect();
	_pending.hadSelection = _field->hasSelectedText();
	_pending.selStart = _field->selectionStart();
	_pending.selEnd = _pending.selStart + _field->selectionLength();
	_pending.cursorPos = _field->cursorPosition();
	_pending.valid = true;
}

void MaskedTextMotion::afterKey(not_null<QKeyEvent*> e) {
	if (!_pending.valid) {
		return;
	}
	_pending.valid = false;
	if (!anim::ExpressiveEnabled() || !_focused) {
		return;
	}
	const auto now = crl::now();
	const auto afterDisplay = _field->displayText();
	const auto &beforeDisplay = _pending.display;
	const auto afterCursor = _field->cursorPosition();
	const auto afterCr = currentCaretRect();
	const auto contents = QRectF(_field->contentsRect());
	const auto fm = QFontMetricsF(_field->font());

	if (afterDisplay != beforeDisplay) {
		auto prefix = 0;
		const auto minLen = std::min(beforeDisplay.size(), afterDisplay.size());
		while (prefix < minLen && beforeDisplay[prefix] == afterDisplay[prefix]) {
			++prefix;
		}
		auto suffix = 0;
		while (suffix < (minLen - prefix)
			&& beforeDisplay[beforeDisplay.size() - 1 - suffix]
				== afterDisplay[afterDisplay.size() - 1 - suffix]) {
			++suffix;
		}
		const auto removedLen = beforeDisplay.size() - prefix - suffix;
		const auto addedLen = afterDisplay.size() - prefix - suffix;

		if (removedLen > 0) {
			const auto removedText = beforeDisplay.mid(prefix, std::min(qsizetype(180), removedLen));
			const auto w = std::max(1., fm.horizontalAdvance(removedText));
			auto leftX = _pending.cursorRect.x();
			if (_pending.hadSelection) {
				leftX = (_pending.cursorPos >= _pending.selEnd)
					? (_pending.cursorRect.x() - w)
					: _pending.cursorRect.x();
			} else if (prefix < _pending.cursorPos) {
				leftX = _pending.cursorRect.x() - w;
			}
			const auto rect = QRectF(
				leftX,
				_pending.cursorRect.y(),
				w,
				_pending.cursorRect.height()).intersected(contents);
			if (!rect.isEmpty() && !removedText.isEmpty()) {
				const auto isBulk = (removedLen >= 4) || _pending.hadSelection;
				if (_deleteGhosts.size() >= 16) {
					_deleteGhosts.erase(_deleteGhosts.begin());
				}
				_deleteGhosts.push_back({
					rect,
					removedText,
					now,
					isBulk ? 240. : 175.,
					isBulk,
				});
				ensureAnimating();
			}
		}
		if (addedLen > 0) {
			const auto addedText = afterDisplay.mid(prefix, std::min(qsizetype(180), addedLen));
			const auto w = std::max(float64(style::ConvertScale(6)), fm.horizontalAdvance(addedText));
			const auto rawX = (afterCursor >= prefix + addedLen)
				? (afterCr.x() - w)
				: afterCr.x();
			const auto rect = QRectF(rawX, afterCr.y(), w, afterCr.height()).intersected(contents);
			if (!rect.isEmpty()) {
				if (_insertPulses.size() >= 12) {
					_insertPulses.erase(_insertPulses.begin());
				}
				const auto isPaste = (addedLen > 4);
				_insertPulses.push_back({
					rect,
					now,
					isPaste ? 260. : 160.,
					isPaste,
				});
				if (!isPaste) {
					_caretTapMs = now;
				}
				ensureAnimating();
			}
		}
	}
	syncCaret(false);
}

bool MaskedTextMotion::onTick(crl::time now) {
	if (!anim::ExpressiveEnabled()) {
		_insertPulses.clear();
		_deleteGhosts.clear();
		_selectionPulses.clear();
		return false;
	}
	const auto dt = _lastTickMs ? std::clamp(float64(now - _lastTickMs), 1., 50.) : 16.;
	_lastTickMs = now;

	const auto prune = [now](auto &vec) {
		vec.erase(
			std::remove_if(vec.begin(), vec.end(), [now](const auto &item) {
				return float64(now - item.startMs) >= item.durationMs;
			}),
			vec.end());
	};
	prune(_insertPulses);
	prune(_deleteGhosts);
	prune(_selectionPulses);

	const auto hasEffects = !_insertPulses.empty()
		|| !_deleteGhosts.empty()
		|| !_selectionPulses.empty();
	const auto caretActive = _focused
		&& _windowActive
		&& _field->isVisible()
		&& !_field->isReadOnly()
		&& !_field->hasSelectedText();

	auto caretGliding = false;
	if (_caretValid && caretActive) {
		const auto dx = _caretTarget.x() - _caretCur.x();
		const auto dy = _caretTarget.y() - _caretCur.y();
		const auto dh = _caretTarget.height() - _caretCur.height();
		if (std::abs(dx) < 0.15 && std::abs(dy) < 0.15 && std::abs(dh) < 0.15) {
			_caretCur = _caretTarget;
		} else {
			const auto factor = 1.0 - std::exp(-dt / 26.0);
			_caretCur = QRectF(
				_caretCur.x() + dx * factor,
				_caretCur.y() + dy * factor,
				_caretTarget.width(),
				_caretCur.height() + dh * factor);
			caretGliding = true;
		}
	}

	if (!hasEffects && !caretActive) {
		return false;
	}
	if (hasEffects) {
		_field->update();
	} else {
		_field->update(caretDirtyRect());
	}
	return hasEffects || caretActive || caretGliding;
}

void MaskedTextMotion::paint() {
	if (!anim::ExpressiveEnabled()) {
		return;
	}
	const auto now = crl::now();
	const auto accent = st::windowActiveTextFg->c;
	const auto hasGhosts = !_deleteGhosts.empty();
	const auto hasPulses = !_insertPulses.empty() || !_selectionPulses.empty();
	const auto caretVisible = _caretValid
		&& _focused
		&& _windowActive
		&& !_field->isReadOnly()
		&& !_field->hasSelectedText();
	if (!hasGhosts && !hasPulses && !caretVisible) {
		return;
	}

	auto p = QPainter(_field.get());
	p.setRenderHint(QPainter::Antialiasing, true);
	p.setClipRect(_field->contentsRect());

	for (const auto &pulse : _selectionPulses) {
		const auto t = std::clamp(float64(now - pulse.startMs) / pulse.durationMs, 0., 1.);
		const auto ease = anim::easeOutCubic(1., t);
		const auto alpha = 0.18 * (1. - ease);
		if (alpha <= 0.004) {
			continue;
		}
		auto fill = accent;
		fill.setAlphaF(alpha);
		p.setPen(Qt::NoPen);
		p.setBrush(fill);
		const auto &r = pulse.rect;
		const auto sweepW = r.width() * (0.25 + 0.75 * ease);
		const auto pill = QRectF(r.x(), r.y() + 1., sweepW, std::max(2., r.height() - 2.));
		const auto rad = std::min(float64(style::ConvertScale(6)), pill.height() / 2.);
		p.drawRoundedRect(pill, rad, rad);
	}

	for (const auto &pulse : _insertPulses) {
		const auto t = std::clamp(float64(now - pulse.startMs) / pulse.durationMs, 0., 1.);
		const auto ease = anim::easeOutCubic(1., t);
		const auto peak = pulse.isPaste ? 0.22 : 0.20;
		const auto alpha = peak * (1. - ease);
		if (alpha <= 0.004) {
			continue;
		}
		auto fill = accent;
		fill.setAlphaF(alpha);
		p.setPen(Qt::NoPen);
		p.setBrush(fill);
		const auto &r = pulse.rect;
		const auto pill = pulse.isPaste
			? QRectF(r.x(), r.y() + 1., r.width() * (0.2 + 0.8 * ease), std::max(2., r.height() - 2.))
			: r.adjusted(-style::ConvertScale(2) * ease, 0., style::ConvertScale(2) * ease, 0.);
		const auto rad = std::min(float64(style::ConvertScale(5)), pill.height() / 2.);
		p.drawRoundedRect(pill, rad, rad);
	}

	for (const auto &ghost : _deleteGhosts) {
		const auto t = std::clamp(float64(now - ghost.startMs) / ghost.durationMs, 0., 1.);
		const auto ease = ghost.isBulk
			? anim::transition(anim::emphasizedDecelerate)(1., t)
			: anim::easeOutCubic(1., t);
		const auto alpha = std::pow(std::max(0., 1. - ease), 1.35) * 0.92;
		if (alpha <= 0.004) {
			continue;
		}
		const auto &rect = ghost.rect;
		if (ghost.isBulk) {
			auto wash = accent;
			wash.setAlphaF(0.12 * (1. - ease));
			p.setPen(Qt::NoPen);
			p.setBrush(wash);
			const auto rad = std::min(float64(style::ConvertScale(6)), rect.height() / 2.);
			p.drawRoundedRect(rect.adjusted(-2., 1., 2., -1.), rad, rad);
		}
		const auto scale = ghost.isBulk ? (1.0 - 0.07 * ease) : (1.0 - 0.42 * ease);
		const auto dx = ghost.isBulk ? 0. : (-float64(style::ConvertScale(2)) * ease);
		const auto dy = ghost.isBulk
			? (-float64(style::ConvertScale(5)) * ease)
			: (-float64(style::ConvertScale(6)) * ease);
		const auto center = rect.center() + QPointF(dx, dy);

		auto textColor = _st.textFg->c;
		textColor.setAlphaF(textColor.alphaF() * alpha);
		p.save();
		p.translate(center);
		p.scale(scale, scale);
		p.setFont(_field->font());
		p.setPen(textColor);
		const auto drawRect = QRectF(
			-rect.width() / 2.,
			-rect.height() / 2.,
			rect.width() + 4.,
			rect.height());
		p.drawText(drawRect, Qt::AlignLeft | Qt::AlignVCenter, ghost.text);
		p.restore();
	}

	if (caretVisible) {
		const auto sinceMove = float64(std::max<crl::time>(0, now - _caretMoveMs));
		auto alpha = 1.0;
		if (sinceMove > 460.0) {
			const auto phase = std::fmod(sinceMove - 460.0, 1050.0) / 1050.0;
			alpha = 0.25 + 0.75 * (0.5 + 0.5 * std::cos(phase * 2.0 * M_PI));
		}
		const auto tapT = std::clamp(float64(now - _caretTapMs) / 110.0, 0., 1.);
		const auto tapScale = (tapT < 1.0)
			? (1.0 + 0.14 * std::sin(tapT * M_PI))
			: 1.0;
		const auto h = _caretCur.height() * tapScale;
		const auto cy = _caretCur.center().y();
		const auto stretch = std::clamp(
			std::abs(_caretTarget.x() - _caretCur.x()) * 0.16,
			0.,
			float64(style::ConvertScale(8)));
		const auto left = (_caretTarget.x() >= _caretCur.x())
			? _caretCur.x()
			: (_caretCur.x() - stretch);
		const auto caretRect = QRectF(
			left,
			cy - h / 2.,
			_caretCur.width() + stretch,
			h);
		_caretLastPaint = caretRect;

		auto caretColor = accent;
		caretColor.setAlphaF(alpha);
		p.setPen(Qt::NoPen);
		p.setBrush(caretColor);
		const auto rad = std::min(caretRect.width(), caretRect.height()) / 2.;
		p.drawRoundedRect(caretRect, rad, rad);
	}
}

} // namespace

MaskedInputField::MaskedInputField(
	QWidget *parent,
	const style::InputField &st,
	rpl::producer<QString> placeholder,
	const QString &val)
: Parent(val, parent)
, _st(st)
, _oldtext(val)
, _placeholderFull(std::move(placeholder)) {
	resize(_st.width, _st.heightMin);

	setFont(_st.style.font);
	setAlignment(_st.textAlign);

	_placeholderFull.value(
	) | rpl::on_next([=](const QString &text) {
		refreshPlaceholder(text);
		setAccessibleName(text);
	}, lifetime());

	style::PaletteChanged(
	) | rpl::on_next([=] {
		updatePalette();
	}, lifetime());
	updatePalette();

	if (_st.textBg->c.alphaF() >= 1. && !_st.borderRadius) {
		setAttribute(Qt::WA_OpaquePaintEvent);
	}

	connect(this, SIGNAL(textChanged(QString)), this, SLOT(onTextChange(QString)));
	connect(this, SIGNAL(cursorPositionChanged(int,int)), this, SLOT(onCursorPositionChanged(int,int)));

	connect(this, SIGNAL(textEdited(QString)), this, SLOT(onTextEdited()));
	connect(this, &MaskedInputField::selectionChanged, [this] {
		Integration::Instance().textActionsUpdated();
		if (const auto motion = FindMaskedTextMotion(this)) {
			motion->onSelectionChanged();
		}
	});

	setStyle(InputStyle::instance());
	QLineEdit::setTextMargins(0, 0, 0, 0);
	setContentsMargins(_textMargins + QMargins(-2, -1, -2, -1));
	setFrame(false);

	setTextMargins(_st.textMargins);

	startPlaceholderAnimation();
	startBorderAnimation();
	finishAnimating();

	InitMaskedTextMotion(this, _st, [this] { return QRectF(cursorRect()); });
	windowActiveValue(
	) | rpl::on_next([=](bool active) {
		if (const auto motion = FindMaskedTextMotion(this)) {
			motion->setWindowActive(active);
		}
	}, lifetime());
}

void MaskedInputField::updatePalette() {
	auto p = palette();
	p.setColor(QPalette::Text, _st.textFg->c);
	p.setColor(QPalette::Highlight, st::msgInBgSelected->c);
	p.setColor(QPalette::HighlightedText, st::historyTextInFgSelected->c);
	setPalette(p);
}

void MaskedInputField::setCorrectedText(QString &now, int &nowCursor, const QString &newText, int newPos) {
	if (newPos < 0 || newPos > newText.size()) {
		newPos = newText.size();
	}
	auto updateText = (newText != now);
	if (updateText) {
		now = newText;
		setText(now);
		startPlaceholderAnimation();
	}
	auto updateCursorPosition = (newPos != nowCursor) || updateText;
	if (updateCursorPosition) {
		nowCursor = newPos;
		setCursorPosition(nowCursor);
	}
}

void MaskedInputField::customUpDown(bool custom) {
	_customUpDown = custom;
}

int MaskedInputField::borderAnimationStart() const {
	return _borderAnimationStart;
}

void MaskedInputField::setTextMargins(const QMargins &mrg) {
	_textMargins = mrg;
	setContentsMargins(_textMargins + QMargins(-2, -1, -2, -1));
	refreshPlaceholder(_placeholderFull.current());
}

void MaskedInputField::paintEvent(QPaintEvent *e) {
	auto p = QPainter(this);

	auto r = rect().intersected(e->rect());
	p.fillRect(r, _st.textBg);
	if (_st.border) {
		p.fillRect(0, height() - _st.border, width(), _st.border, _st.borderFg->b);
	}
	auto errorDegree = _a_error.value(_error ? 1. : 0.);
	auto focusedDegree = _a_focused.value(_focused ? 1. : 0.);
	auto borderShownDegree = _a_borderShown.value(1.);
	auto borderOpacity = _a_borderOpacity.value(_borderVisible ? 1. : 0.);
	if (_st.borderActive && (borderOpacity > 0.)) {
		auto borderStart = std::clamp(_borderAnimationStart, 0, width());
		auto borderFrom
			= int(base::SafeRound(borderStart * (1. - borderShownDegree)));
		const auto borderRest = width() - borderStart;
		const auto shownTo
			= int(base::SafeRound(borderRest * borderShownDegree));
		auto borderTo = borderStart + shownTo;
		if (borderTo > borderFrom) {
			auto borderFg = anim::brush(_st.borderFgActive, _st.borderFgError, errorDegree);
			p.setOpacity(borderOpacity);
			p.fillRect(borderFrom, height() - _st.borderActive, borderTo - borderFrom, _st.borderActive, borderFg);
			p.setOpacity(1);
		}
	}

	p.setClipRect(r);
	if (_st.placeholderScale > 0. && !_placeholderPath.isEmpty()) {
		auto placeholderShiftDegree = _a_placeholderShifted.value(_placeholderShifted ? 1. : 0.);
		p.save();
		p.setClipRect(r);

		auto placeholderTop = anim::interpolate(0, _st.placeholderShift, placeholderShiftDegree);
		auto placeholderLeft = anim::interpolate(0, _st.placeholderShiftLeft, placeholderShiftDegree);

		QRect r(rect().marginsRemoved(_textMargins + _st.placeholderMargins));
		r.translate(placeholderLeft, placeholderTop);
		if (style::RightToLeft()) r.moveLeft(width() - r.left() - r.width());

		auto placeholderScale = 1. - (1. - _st.placeholderScale) * placeholderShiftDegree;
		auto placeholderFg = anim::color(_st.placeholderFg, _st.placeholderFgActive, focusedDegree);
		placeholderFg = anim::color(placeholderFg, _st.placeholderFgError, errorDegree);

		PainterHighQualityEnabler hq(p);
		p.setPen(Qt::NoPen);
		p.setBrush(placeholderFg);
		p.translate(r.topLeft());
		p.scale(placeholderScale, placeholderScale);
		p.drawPath(_placeholderPath);

		p.restore();
	} else if (!_placeholder.isEmpty()) {
		auto placeholderHiddenDegree = _a_placeholderShifted.value(_placeholderShifted ? 1. : 0.);
		if (placeholderHiddenDegree < 1.) {
			p.setOpacity(1. - placeholderHiddenDegree);
			p.save();
			p.setClipRect(r);

			auto placeholderLeft = anim::interpolate(0, -_st.placeholderShift, placeholderHiddenDegree);

			QRect r(rect().marginsRemoved(_textMargins + _st.placeholderMargins));
			r.moveLeft(r.left() + placeholderLeft);
			if (style::RightToLeft()) r.moveLeft(width() - r.left() - r.width());

			p.setFont(_st.placeholderFont);
			p.setPen(anim::pen(_st.placeholderFg, _st.placeholderFgActive, focusedDegree));
			p.drawText(r, _placeholder, _st.placeholderAlign);

			p.restore();
			p.setOpacity(1.);
		}
	}

	paintAdditionalPlaceholder(p);
	QLineEdit::paintEvent(e);
	if (const auto motion = FindMaskedTextMotion(this)) {
		motion->paint();
	}
}

QString MaskedInputField::getDisplayedText() const {
	auto result = getLastText();
	if (!_lastPreEditText.isEmpty()) {
		result = result.mid(0, _oldcursor)
			+ _lastPreEditText
			+ result.mid(_oldcursor);
	}
	return result;
}

void MaskedInputField::startBorderAnimation() {
	auto borderVisible = (_error || _focused);
	if (_borderVisible != borderVisible) {
		_borderVisible = borderVisible;
		if (_borderVisible) {
			if (_a_borderOpacity.animating()) {
				_a_borderOpacity.start([this] { update(); }, 0., 1., _st.duration);
			} else {
				_a_borderShown.start([this] { update(); }, 0., 1., _st.duration);
			}
		} else if (qFuzzyCompare(_a_borderShown.value(1.), 0.)) {
			_a_borderShown.stop();
			_a_borderOpacity.stop();
		} else {
			_a_borderOpacity.start([this] { update(); }, 1., 0., _st.duration);
		}
	}
}

void MaskedInputField::focusInEvent(QFocusEvent *e) {
	_borderAnimationStart = (e->reason() == Qt::MouseFocusReason) ? mapFromGlobal(QCursor::pos()).x() : (width() / 2);
	setFocused(true);
	QLineEdit::focusInEvent(e);
	focused();
}

void MaskedInputField::focusOutEvent(QFocusEvent *e) {
	setFocused(false);
	QLineEdit::focusOutEvent(e);
	blurred();
}

void MaskedInputField::setFocused(bool focused) {
	if (_focused != focused) {
		_focused = focused;
		_a_focused.start([this] { update(); }, _focused ? 0. : 1., _focused ? 1. : 0., _st.duration);
		startPlaceholderAnimation();
		startBorderAnimation();
		if (const auto motion = FindMaskedTextMotion(this)) {
			motion->setFocused(focused);
		}
	}
}

void MaskedInputField::resizeEvent(QResizeEvent *e) {
	refreshPlaceholder(_placeholderFull.current());
	_borderAnimationStart = width() / 2;
	QLineEdit::resizeEvent(e);
}

void MaskedInputField::refreshPlaceholder(const QString &text) {
	const auto availableWidth = width() - _textMargins.left() - _textMargins.right() - _st.placeholderMargins.left() - _st.placeholderMargins.right() - 1;
	if (_st.placeholderScale > 0.) {
		auto placeholderFont = _st.placeholderFont->f;
		placeholderFont.setStyleStrategy(QFont::PreferMatch);
		const auto metrics = QFontMetrics(placeholderFont);
		_placeholder = metrics.elidedText(text, Qt::ElideRight, availableWidth);
		_placeholderPath = QPainterPath();
		if (!_placeholder.isEmpty()) {
			const auto result = style::FindAdjustResult(placeholderFont);
			const auto ascent = result ? result->iascent : metrics.ascent();
			_placeholderPath.addText(0, ascent, placeholderFont, _placeholder);
		}
	} else {
		_placeholder = _st.placeholderFont->elided(text, availableWidth);
	}
	update();
}

void MaskedInputField::setPlaceholder(rpl::producer<QString> placeholder) {
	_placeholderFull = std::move(placeholder);
}

void MaskedInputField::contextMenuEvent(QContextMenuEvent *e) {
	if (const auto menu = createStandardContextMenu()) {
		_contextMenu = base::make_unique_q<PopupMenu>(this, menu);
		_contextMenu->popup(e->globalPos());
	}
}

void MaskedInputField::inputMethodEvent(QInputMethodEvent *e) {
	QLineEdit::inputMethodEvent(e);
	_lastPreEditText = e->preeditString();
	if (const auto motion = FindMaskedTextMotion(this)) {
		motion->syncCaret(false);
	}
	update();
}

void MaskedInputField::showError() {
	showErrorNoFocus();
	if (!hasFocus()) {
		setFocus();
	}
}

void MaskedInputField::showErrorNoFocus() {
	setErrorShown(true);
}

void MaskedInputField::hideError() {
	setErrorShown(false);
}

void MaskedInputField::setErrorShown(bool error) {
	if (_error != error) {
		_error = error;
		_a_error.start([this] { update(); }, _error ? 0. : 1., _error ? 1. : 0., _st.duration);
		startBorderAnimation();
	}
}

QSize MaskedInputField::sizeHint() const {
	return geometry().size();
}

QSize MaskedInputField::minimumSizeHint() const {
	return geometry().size();
}

void MaskedInputField::setDisplayFocused(bool focused) {
	setFocused(focused);
	finishAnimating();
}

void MaskedInputField::finishAnimating() {
	_a_focused.stop();
	_a_error.stop();
	_a_placeholderShifted.stop();
	_a_borderShown.stop();
	_a_borderOpacity.stop();
	update();
}

void MaskedInputField::setPlaceholderHidden(bool forcePlaceholderHidden) {
	_forcePlaceholderHidden = forcePlaceholderHidden;
	startPlaceholderAnimation();
}

void MaskedInputField::startPlaceholderAnimation() {
	auto placeholderShifted = _forcePlaceholderHidden || (_focused && _st.placeholderScale > 0.) || !getLastText().isEmpty();
	if (_placeholderShifted != placeholderShifted) {
		_placeholderShifted = placeholderShifted;
		_a_placeholderShifted.start([this] { update(); }, _placeholderShifted ? 0. : 1., _placeholderShifted ? 1. : 0., _st.duration);
	}
}

QRect MaskedInputField::placeholderRect() const {
	return rect().marginsRemoved(_textMargins + _st.placeholderMargins);
}

style::font MaskedInputField::phFont() {
	return _st.style.font;
}

void MaskedInputField::placeholderAdditionalPrepare(QPainter &p) {
	p.setFont(_st.style.font);
	p.setPen(_st.placeholderFg);
}

void MaskedInputField::keyPressEvent(QKeyEvent *e) {
	QString wasText(_oldtext);
	int32 wasCursor(_oldcursor);

	if (const auto motion = FindMaskedTextMotion(this)) {
		motion->beforeKey(e);
	}
	if (_customUpDown && (e->key() == Qt::Key_Up || e->key() == Qt::Key_Down || e->key() == Qt::Key_PageUp || e->key() == Qt::Key_PageDown)) {
		e->ignore();
	} else if (e == QKeySequence::DeleteStartOfWord && hasSelectedText()) {
		e->accept();
		backspace();
	} else {
		QLineEdit::keyPressEvent(e);
	}
	if (const auto motion = FindMaskedTextMotion(this)) {
		motion->afterKey(e);
	}

	auto newText = text();
	auto newCursor = cursorPosition();
	if (wasText == newText && wasCursor == newCursor) { // call correct manually
		correctValue(wasText, wasCursor, newText, newCursor);
		_oldtext = newText;
		_oldcursor = newCursor;
		if (wasText != _oldtext) changed();
		startPlaceholderAnimation();
	}
	if (e->key() == Qt::Key_Escape) {
		e->ignore();
		cancelled();
	} else if (e->key() == Qt::Key_Return || e->key() == Qt::Key_Enter) {
		submitted(e->modifiers());
#ifdef Q_OS_MACOS
	} else if (e->key() == Qt::Key_E && e->modifiers().testFlag(Qt::ControlModifier)) {
		auto selected = selectedText();
		if (!selected.isEmpty() && echoMode() == QLineEdit::Normal) {
			QGuiApplication::clipboard()->setText(selected, QClipboard::FindBuffer);
		}
#endif // Q_OS_MACOS
	}
}

void MaskedInputField::onTextEdited() {
	QString wasText(_oldtext), newText(text());
	int32 wasCursor(_oldcursor), newCursor(cursorPosition());

	correctValue(wasText, wasCursor, newText, newCursor);
	_oldtext = newText;
	_oldcursor = newCursor;
	if (wasText != _oldtext) changed();
	startPlaceholderAnimation();

	Integration::Instance().textActionsUpdated();
}

void MaskedInputField::onTextChange(const QString &text) {
	_oldtext = QLineEdit::text();
	setErrorShown(false);
	Integration::Instance().textActionsUpdated();
}

void MaskedInputField::onCursorPositionChanged(int oldPosition, int position) {
	_oldcursor = position;
	if (const auto motion = FindMaskedTextMotion(this)) {
		motion->syncCaret(false);
	}
}

} // namespace Ui
