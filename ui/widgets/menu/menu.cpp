// This file is part of Desktop App Toolkit,
// a set of libraries for developing nice desktop applications.
//
// For license and copyright information please follow this link:
// https://github.com/desktop-app/legal/blob/master/LEGAL
//
#include "ui/widgets/menu/menu.h"

#include "base/flat_map.h"
#include "ui/effects/animations.h"
#include "ui/effects/animation_value.h"
#include "ui/ui_utility.h"
#include "ui/widgets/menu/menu_action.h"
#include "ui/widgets/menu/menu_item_base.h"
#include "ui/widgets/menu/menu_separator.h"
#include "ui/widgets/scroll_area.h"
#include "styles/palette.h"
#include "styles/style_widgets.h"

#include <QtCore/QRectF>
#include <QtGui/QtEvents>
#include <QtWidgets/QApplication>

#include <algorithm>

namespace Ui::Menu {
namespace {

struct HoverGlideState {
	Ui::Animations::Simple yAnim;
	Ui::Animations::Simple hAnim;
	Ui::Animations::Simple alphaAnim;
	QRectF rect;
	float64 targetY = 0.;
	float64 targetH = 0.;
	bool visible = false;
	bool hasRect = false;
	bool fadePending = false;
};

base::flat_map<const Menu*, HoverGlideState*> sHoverGlides;

} // namespace

Menu::Menu(QWidget *parent, const style::Menu &st)
: RpWidget(parent)
, _st(st) {
	init();
}

Menu::Menu(QWidget *parent, QMenu *menu, const style::Menu &st)
: RpWidget(parent)
, _st(st)
, _wappedMenu(menu) {
	init();

	_wappedMenu->setParent(this);
	for (auto action : _wappedMenu->actions()) {
		addAction(action);
	}
	_wappedMenu->hide();
}

Menu::~Menu() {
	// Detach before destroying: ~QWidget of a visible item re-enters us
	// synchronously through sendSyntheticEnterLeave(), and MSVC's vector
	// keeps its old size() while _Destroy_range nulls the entries.
	base::take(_actionWidgets);
}

void Menu::init() {
	resize(_forceWidth ? _forceWidth : _st.widthMin, _st.skip * 2);

	setMouseTracking(true);

	const auto glide = lifetime().make_state<HoverGlideState>();
	sHoverGlides.insert_or_assign(this, glide);
	lifetime().add([this] {
		sHoverGlides.erase(this);
	});

	if (_st.itemBg->c.alpha() == 255) {
		setAttribute(Qt::WA_OpaquePaintEvent);
	}

	paintRequest(
	) | rpl::on_next([=](const QRect &clip) {
		QPainter(this).fillRect(clip, _st.itemBg);
	}, lifetime());

	positionValue(
	) | rpl::on_next([=] {
		handleMouseMove(QCursor::pos());
	}, lifetime());
}

not_null<QAction*> Menu::addAction(
		const QString &text,
		Fn<void()> callback,
		const style::icon *icon,
		const style::icon *iconOver) {
	auto action = CreateAction(this, text, std::move(callback));
	return addAction(std::move(action), icon, iconOver);
}

not_null<QAction*> Menu::addAction(
		const QString &text,
		std::unique_ptr<QMenu> submenu,
		const style::icon *icon,
		const style::icon *iconOver) {
	const auto action = new QAction(text, this);
	action->setMenu(submenu.release());
	return addAction(action, icon, iconOver);
}

not_null<QAction*> Menu::addAction(
		not_null<QAction*> action,
		const style::icon *icon,
		const style::icon *iconOver) {
	if (action->isSeparator()) {
		return addSeparator();
	}
	auto item = base::make_unique_q<Action>(
		this,
		_st,
		std::move(action),
		icon,
		iconOver ? iconOver : icon);
	return addAction(std::move(item));
}

not_null<QAction*> Menu::addAction(base::unique_qptr<ItemBase> widget) {
	return insertAction(_actions.size(), std::move(widget));
}

not_null<QAction*> Menu::insertAction(
		int position,
		base::unique_qptr<ItemBase> widget) {
	Expects(position >= 0 && position <= _actions.size());
	Expects(position >= 0 && position <= _actionWidgets.size());

	const auto raw = widget.get();
	const auto action = raw->action();
	_actions.insert(begin(_actions) + position, action);

	raw->show();
	raw->setIndex(position);
	for (auto i = position, to = int(_actionWidgets.size()); i != to; ++i) {
		_actionWidgets[i]->setIndex(i + 1);
	}
	_actionWidgets.insert(
		begin(_actionWidgets) + position,
		std::move(widget));

	const auto syncHoverGlide = [this] {
		const auto it = sHoverGlides.find(this);
		if (it == end(sHoverGlides)) {
			return;
		}
		const auto g = it->second;
		const auto insetX = style::ConvertScale(6);
		const auto pillW = std::max(0, width() - 2 * insetX);
		const auto curY = g->yAnim.value(g->targetY);
		const auto curH = std::max(0., g->hAnim.value(g->targetH));
		const auto alpha = std::clamp(
			g->alphaAnim.value(g->visible ? 1. : 0.),
			0.,
			1.);
		g->rect = QRectF(insetX, curY, pillW, curH);
		setProperty("caelestia_menu_hover_rect", g->rect);
		setProperty("caelestia_menu_hover_alpha", alpha);
		if (!g->visible && alpha <= 0.005) {
			g->hasRect = false;
		}
		for (const auto &item : _actionWidgets) {
			if (item && !item->isHidden()) {
				item->update();
			}
		}
	};

	raw->selects(
	) | rpl::on_next([=](const CallbackData &data) {
		if (!data.selected) {
			if (!findSelectedAction()
				&& data.index < _actionWidgets.size()
				&& _childShownAction == data.action) {
				const auto widget = _actionWidgets[data.index].get();
				widget->setSelected(true, widget->lastTriggeredSource());
				return;
			}
			if (const auto it = sHoverGlides.find(this);
				it != end(sHoverGlides)) {
				const auto g = it->second;
				g->fadePending = true;
				PostponeCall(this, [=] {
					const auto it2 = sHoverGlides.find(this);
					if (it2 == end(sHoverGlides)) {
						return;
					}
					const auto g2 = it2->second;
					if (!g2->fadePending) {
						return;
					}
					g2->fadePending = false;
					if (!findSelectedAction() && g2->visible) {
						g2->visible = false;
						if (anim::ExpressiveEnabled() && !anim::Disabled()) {
							g2->alphaAnim.start(
								syncHoverGlide,
								g2->alphaAnim.value(1.),
								0.,
								160,
								anim::transition(anim::expressiveEffects));
						} else {
							g2->alphaAnim.stop();
							g2->hasRect = false;
							syncHoverGlide();
						}
					}
				});
			}
			return;
		}
		_lastSelectedByMouse = (data.source == TriggeredSource::Mouse);
		for (auto i = 0; i < _actionWidgets.size(); i++) {
			if (_actionWidgets[i].get() != raw) {
				_actionWidgets[i]->setSelected(false);
			}
		}
		if (const auto it = sHoverGlides.find(this);
			it != end(sHoverGlides)) {
			const auto g = it->second;
			g->fadePending = false;
			if (anim::ExpressiveEnabled()
				&& !anim::Disabled()
				&& (dynamic_cast<const Action*>(raw)
					|| raw->property("caelestia_pill_hover").toBool())
				&& raw->height() > 0) {
				const auto insetX = style::ConvertScale(6);
				const auto insetY = style::ConvertScale(2);
				const auto targetY = float64(raw->y() + insetY);
				const auto targetH = float64(
					std::max(1, raw->height() - 2 * insetY));
				const auto pillW = std::max(0, width() - 2 * insetX);
				const auto curAlpha = g->alphaAnim.value(g->visible ? 1. : 0.);
				g->targetY = targetY;
				g->targetH = targetH;
				if (g->hasRect && curAlpha > 0.05) {
					g->yAnim.start(
						syncHoverGlide,
						g->rect.y(),
						targetY,
						240,
						anim::transition(anim::expressiveSpatial));
					g->hAnim.start(
						syncHoverGlide,
						g->rect.height(),
						targetH,
						240,
						anim::transition(anim::expressiveSpatial));
				} else {
					g->yAnim.stop();
					g->hAnim.stop();
					g->rect = QRectF(insetX, targetY, pillW, targetH);
					g->hasRect = true;
				}
				if (!g->visible) {
					g->visible = true;
					g->alphaAnim.start(
						syncHoverGlide,
						curAlpha,
						1.,
						160,
						anim::transition(anim::expressiveEffects));
				}
				syncHoverGlide();
			} else {
				g->visible = false;
				g->hasRect = false;
				g->yAnim.stop();
				g->hAnim.stop();
				g->alphaAnim.stop();
				setProperty("caelestia_menu_hover_alpha", 0.);
			}
		}
		if (_activatedCallback) {
			_activatedCallback(data);
		}
	}, raw->lifetime());

	raw->clicks(
	) | rpl::on_next([=](const CallbackData &data) {
		if (_triggeredCallback) {
			_triggeredCallback(data);
		}
	}, raw->lifetime());

	QObject::connect(action.get(), &QAction::changed, raw, [=] {
		// Select an item under mouse that was disabled and became enabled.
		if (_lastSelectedByMouse
			&& !findSelectedAction()
			&& action->isEnabled()) {
			updateSelected(QCursor::pos());
		}
	});

	raw->minWidthValue(
	) | rpl::skip(1) | rpl::filter([=] {
		return !_forceWidth;
	}) | rpl::on_next([=] {
		resizeFromInner(recountWidth(), height());
	}, raw->lifetime());

	raw->heightValue(
	) | rpl::skip(1) | rpl::on_next([=] {
		resizeFromInner(width(), recountHeight());
	}, raw->lifetime());

	resizeFromInner(recountWidth(), recountHeight());

	updateSelected(QCursor::pos());

	return action;
}

int Menu::recountWidth() const {
	return _forceWidth
		? _forceWidth
		: std::clamp(
			(_actionWidgets.empty()
				? 0
				: (*ranges::max_element(
					_actionWidgets,
					std::less<>(),
					&ItemBase::minWidth))->minWidth()),
			_st.widthMin,
			_st.widthMax);
}

int Menu::recountHeight() const {
	auto result = 0;
	for (const auto &widget : _actionWidgets) {
		if (widget->y() != result) {
			widget->move(0, result);
		}
		result += widget->height();
	}
	return result;
}

void Menu::removeAction(int position) {
	Expects(position >= 0 && position < actions().size());

	// Detached, not erased in place: erasing runs the widget's destructor
	// while the vector is still shifting its tail down, so a re-entrant pass
	// (destroying an item fires its selection stream) would walk a
	// stale-size vector with moved-from entries in it.
	auto widget = base::take(_actionWidgets[position]);
	_actionWidgets.erase(begin(_actionWidgets) + position);
	for (auto i = position, to = int(_actionWidgets.size()); i != to; ++i) {
		_actionWidgets[i]->setIndex(i);
	}

	// The widget goes first, like in clearActions() and clearLastSeparator():
	// an item reads action() while it is being torn down, so the action has
	// to outlive it.
	widget = nullptr;
	if (_actions[position]->parent() == this) {
		delete _actions[position];
	}
	_actions.erase(begin(_actions) + position);
	resizeFromInner(width(), recountHeight());
}

not_null<QAction*> Menu::addSeparator(const style::MenuSeparator *st) {
	const auto separator = new QAction(this);
	separator->setSeparator(true);
	auto item = base::make_unique_q<Separator>(
		this,
		_st,
		st ? *st : _st.separator,
		separator);
	return addAction(std::move(item));
}

void Menu::clearActions() {
	// Detached, not cleared: destroying an item widget can re-enter us.
	base::take(_actionWidgets);
	for (auto action : base::take(_actions)) {
		if (action->parent() == this) {
			delete action;
		}
	}
	resizeFromInner(_forceWidth ? _forceWidth : _st.widthMin, _st.skip * 2);
}

void Menu::clearLastSeparator() {
	if (_actionWidgets.empty() || _actions.empty()) {
		return;
	}
	if (_actionWidgets.back()->action() == _actions.back()) {
		if (_actions.back()->isSeparator()) {
			resizeFromInner(
				width(),
				height() - _actionWidgets.back()->height());
			// Detached, not popped in place: pop_back() runs the widget's
			// destructor while the vector still reports the old size, so a
			// re-entrant pass would walk a destroyed entry.
			auto widget = base::take(_actionWidgets.back());
			_actionWidgets.pop_back();
			widget = nullptr;
			if (_actions.back()->parent() == this) {
				delete _actions.back();
				_actions.pop_back();
			}
		}
	}
}

void Menu::finishAnimating() {
	if (const auto it = sHoverGlides.find(this); it != end(sHoverGlides)) {
		const auto g = it->second;
		g->yAnim.stop();
		g->hAnim.stop();
		g->alphaAnim.stop();
		g->fadePending = false;
		if (const auto sel = findSelectedAction();
			sel
			&& anim::ExpressiveEnabled()
			&& (dynamic_cast<const Action*>(sel)
				|| sel->property("caelestia_pill_hover").toBool())) {
			const auto insetX = style::ConvertScale(6);
			const auto insetY = style::ConvertScale(2);
			g->targetY = float64(sel->y() + insetY);
			g->targetH = float64(std::max(1, sel->height() - 2 * insetY));
			g->rect = QRectF(
				insetX,
				g->targetY,
				std::max(0, width() - 2 * insetX),
				g->targetH);
			g->visible = true;
			g->hasRect = true;
			setProperty("caelestia_menu_hover_rect", g->rect);
			setProperty("caelestia_menu_hover_alpha", 1.);
		} else {
			g->visible = false;
			g->hasRect = false;
			setProperty("caelestia_menu_hover_alpha", 0.);
		}
	}
	for (const auto &widget : _actionWidgets) {
		widget->finishAnimating();
	}
}

bool Menu::empty() const {
	return _actionWidgets.empty();
}

void Menu::resizeFromInner(int w, int h) {
	if (const auto s = QSize(w, h); s != size()) {
		resize(s);
		if (const auto it = sHoverGlides.find(this); it != end(sHoverGlides)) {
			const auto g = it->second;
			if (const auto sel = findSelectedAction();
				sel && !g->yAnim.animating() && g->hasRect) {
				const auto insetX = style::ConvertScale(6);
				const auto insetY = style::ConvertScale(2);
				g->targetY = float64(sel->y() + insetY);
				g->targetH = float64(std::max(1, sel->height() - 2 * insetY));
				g->rect = QRectF(
					insetX,
					g->targetY,
					std::max(0, w - 2 * insetX),
					g->targetH);
				setProperty("caelestia_menu_hover_rect", g->rect);
			}
		}
		_resizesFromInner.fire({});
	}
}

QRect Menu::visibleRect() const {
	return (_visibleBottom > _visibleTop)
		? QRect(0, _visibleTop, width(), _visibleBottom - _visibleTop)
		: rect();
}

void Menu::visibleTopBottomUpdated(
		int visibleTop,
		int visibleBottom) {
	_visibleTop = visibleTop;
	_visibleBottom = visibleBottom;
}

rpl::producer<> Menu::resizesFromInner() const {
	return _resizesFromInner.events();
}

rpl::producer<ScrollToRequest> Menu::scrollToRequests() const {
	return _scrollToRequests.events();
}

void Menu::setShowSource(TriggeredSource source) {
	_motions = 0;
	_mousePopupPosition = QCursor::pos();
	const auto mouseSelection = (source == TriggeredSource::Mouse);
	setSelected([&] {
		if (mouseSelection) {
			return -1;
		}
		for (auto i = 0, count = int(_actions.size()); i != count; ++i) {
			const auto widget = _actionWidgets[i].get();
			if (widget->isEnabled() && !widget->action()->isSeparator()) {
				return i;
			}
		}
		return -1;
	}(), mouseSelection);
}


const std::vector<not_null<QAction*>> &Menu::actions() const {
	return _actions;
}

QPoint Menu::lastMouseGlobal() const {
	return _lastMouseGlobal.value_or(QCursor::pos());
}

void Menu::setLastMouseGlobal(QPoint position) {
	_lastMouseGlobal = position;
	if (_mouseMovedCallback) {
		_mouseMovedCallback(position);
	}
}

ItemBase *Menu::itemForAction(not_null<QAction*> action) const {
	const auto i = ranges::find(_actions, action);
	return (i != end(_actions))
		? _actionWidgets[std::distance(begin(_actions), i)].get()
		: nullptr;
}

void Menu::setForceWidth(int forceWidth) {
	_forceWidth = forceWidth;
	resizeFromInner(_forceWidth, height());
}

void Menu::updateSelected(QPoint globalPosition) {
	if (_mouseSelectionFrozen) {
		return;
	}
	const auto p = mapFromGlobal(globalPosition) - QPoint(0, _st.skip);
	for (const auto &widget : _actionWidgets) {
		const auto widgetRect = QRect(widget->pos(), widget->size());
		if (widgetRect.contains(p)) {
			_lastSelectedByMouse = true;

			// It may actually fail to become selected (if it is disabled).
			widget->setSelected(true);
			break;
		}
	}
}

void Menu::itemPressed(TriggeredSource source) {
	if (const auto action = findSelectedAction()) {
		if (action->lastTriggeredSource() == source) {
			action->setClicked(source);
		}
	}
}

void Menu::keyPressEvent(QKeyEvent *e) {
	const auto key = e->key();
	if (!_keyPressDelegate || !_keyPressDelegate(key)) {
		handleKeyPress(e);
	}
}

ItemBase *Menu::findSelectedAction() const {
	const auto it = ranges::find_if(_actionWidgets, &ItemBase::isSelected);
	return (it == end(_actionWidgets)) ? nullptr : it->get();
}

void Menu::handleKeyPress(not_null<QKeyEvent*> e) {
	const auto key = e->key();
	const auto selected = findSelectedAction();
	if ((key != Qt::Key_Up && key != Qt::Key_Down) || _actions.empty()) {
		if (selected) {
			selected->handleKeyPress(e);
		}
		return;
	}

	const auto delta = (key == Qt::Key_Down ? 1 : -1);
	auto start = selected ? selected->index() : -1;
	if (start < 0 || start >= _actions.size()) {
		start = (delta > 0) ? (_actions.size() - 1) : 0;
	}
	auto newSelected = start;
	do {
		newSelected += delta;
		if (newSelected < 0) {
			newSelected += _actions.size();
		} else if (newSelected >= _actions.size()) {
			newSelected -= _actions.size();
		}
	} while (newSelected != start
		&& (!_actionWidgets[newSelected]->isEnabled()));

	if (_actionWidgets[newSelected]->isEnabled()) {
		setSelected(newSelected, false);
	}
}

void Menu::clearSelection() {
	setSelected(-1, false);
}

void Menu::clearMouseSelection() {
	const auto selected = findSelectedAction();
	const auto mouseSelection = selected
		? (selected->lastTriggeredSource() == TriggeredSource::Mouse)
		: false;
	if (mouseSelection && !_childShownAction) {
		clearSelection();
	}
}

void Menu::setSelected(int selected, bool isMouseSelection) {
	if (selected >= _actionWidgets.size()) {
		selected = -1;
	}
	const auto source = isMouseSelection
		? TriggeredSource::Mouse
		: TriggeredSource::Keyboard;
	if (selected >= 0 && source == TriggeredSource::Keyboard) {
		const auto widget = _actionWidgets[selected].get();
		_scrollToRequests.fire({
			widget->y(),
			widget->y() + widget->height(),
		});
	}
	if (const auto selectedItem = findSelectedAction()) {
		if (selectedItem->index() == selected) {
			return;
		}
		selectedItem->setSelected(false, source);
	}
	if (selected >= 0) {
		_actionWidgets[selected].get()->setSelected(true, source);
	}
}

bool Menu::hasMouseMoved(const QPoint &globalPosition) const {
	// determines if the mouse has moved (ie its initial position has
	// changed by more than QApplication::startDragDistance()
	// or if there were at least 6 mouse motions)
	return _motions > 6
		|| QApplication::startDragDistance()
			< (_mousePopupPosition - globalPosition).manhattanLength();
}

void Menu::mouseMoved() {
	_motions++;
}

void Menu::mouseMoveEvent(QMouseEvent *e) {
	handleMouseMove(e->globalPos());
}

void Menu::handleMouseMove(QPoint globalPosition) {
	setLastMouseGlobal(globalPosition);
	const auto margins = style::margins(0, _st.skip, 0, _st.skip);
	const auto visible = visibleRect();
	const auto inner = rect().marginsRemoved(margins).intersected(visible);
	const auto localPosition = mapFromGlobal(globalPosition);
	if (inner.contains(localPosition)) {
		updateSelected(globalPosition);
	} else {
		clearMouseSelection();
		if (_mouseMoveDelegate) {
			_mouseMoveDelegate(globalPosition);
		}
	}
}

void Menu::mousePressEvent(QMouseEvent *e) {
	handleMousePress(e->globalPos());
}

void Menu::mouseReleaseEvent(QMouseEvent *e) {
	handleMouseRelease(e->globalPos());
}

void Menu::handleMousePress(QPoint globalPosition) {
	handleMouseMove(globalPosition);
	const auto margins = style::margins(0, _st.skip, 0, _st.skip);
	const auto visible = visibleRect();
	const auto inner = rect().marginsRemoved(margins).intersected(visible);
	const auto localPosition = mapFromGlobal(globalPosition);
	const auto pressed = (inner.contains(localPosition)
		&& _lastSelectedByMouse)
		? findSelectedAction()
		: nullptr;
	if (pressed) {
		pressed->setClicked();
	} else {
		if (_mousePressDelegate) {
			_mousePressDelegate(globalPosition);
		}
	}
}

void Menu::handleMouseRelease(QPoint globalPosition) {
	if (_pressedOutside) {
		_pressedOutside = false;
		updateSelected(globalPosition);
		if (const auto selected = findSelectedAction()) {
			selected->setClicked(TriggeredSource::Mouse);
		}
		return;
	}
	const auto margins = style::margins(0, _st.skip, 0, _st.skip);
	const auto visible = visibleRect();
	const auto inner = rect().marginsRemoved(margins).intersected(visible);
	if (!inner.contains(mapFromGlobal(globalPosition))
		&& _mouseReleaseDelegate) {
		_mouseReleaseDelegate(globalPosition);
	}
}

void Menu::handlePressedOutside(QPoint globalPosition) {
	_pressedOutside = true;
	updateSelected(globalPosition);
}

} // namespace Ui::Menu
