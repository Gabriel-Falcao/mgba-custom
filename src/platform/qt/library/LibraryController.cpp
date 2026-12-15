/* Copyright (c) 2014-2017 waddlesplash
 * Copyright (c) 2014-2020 Jeffrey Pfau
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */
#include "library/LibraryController.h"
#include "library/moc_LibraryController.cpp"

#include "ConfigController.h"
#include "GBAApp.h"
#include "LibraryArt.h"
#include "LibraryModel.h"
#include "utils.h"

#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QFrame>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonObject>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListView>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QShortcut>
#include <QSlider>
#include <QSortFilterProxyModel>
#include <QStyledItemDelegate>
#include <QTimer>
#include <QToolButton>
#include <QTreeView>
#include <QUrl>
#include <QVBoxLayout>

#include <functional>

using namespace QGBA;

namespace {

// Lowercase and strip accents, so "pokemon" finds "Pokémon".
QString foldForSearch(const QString& in) {
	QString d = in.normalized(QString::NormalizationForm_D);
	QString out;
	out.reserve(d.size());
	for (QChar c : d) {
		if (c.category() != QChar::Mark_NonSpacing) {
			out.append(c.toCaseFolded());
		}
	}
	return out;
}

// Search filter over title, publisher, region, platform and file name.
class LibraryFilterModel : public QSortFilterProxyModel {
public:
	using QSortFilterProxyModel::QSortFilterProxyModel;

	void setWords(const QStringList& words) {
		m_words = words;
		invalidate();
	}

protected:
	bool filterAcceptsRow(int row, const QModelIndex& parent) const override {
		if (m_words.isEmpty()) {
			return true;
		}
		QAbstractItemModel* src = sourceModel();
		QModelIndex idx = src->index(row, LibraryModel::COL_NAME, parent);
		if (!idx.data(LibraryModel::IsGameRole).toBool()) {
			return false; // folder rows are kept by recursive filtering
		}
		QString hay = idx.data(Qt::DisplayRole).toString() + ' '
		    + src->index(row, LibraryModel::COL_PUBLISHER, parent).data().toString() + ' '
		    + src->index(row, LibraryModel::COL_REGION, parent).data().toString() + ' '
		    + src->index(row, LibraryModel::COL_PLATFORM, parent).data().toString() + ' '
		    + QFileInfo(idx.data(LibraryModel::FullPathRole).toString()).fileName();
		hay = foldForSearch(hay);
		for (const QString& w : m_words) {
			if (!hay.contains(w)) {
				return false;
			}
		}
		return true;
	}

private:
	QStringList m_words;
};

}

namespace QGBA {

// Draws a game as a cover "card": art on top, title and platform/region below.
class LibraryGridDelegate : public QStyledItemDelegate {
public:
	using QStyledItemDelegate::QStyledItemDelegate;

	void setCoverSize(int size) {
		m_size = size;
		m_scaled.clear();
	}

	QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex&) const override {
		QFontMetrics fm(option.font);
		return QSize(m_size + 20, m_size + 20 + fm.height() * 3 + 6);
	}

	void paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const override {
		painter->save();
		painter->setRenderHint(QPainter::Antialiasing);
		painter->setRenderHint(QPainter::SmoothPixmapTransform);

		QRect r = option.rect.adjusted(4, 4, -4, -4);
		const QPalette& pal = option.palette;
		bool selected = option.state & QStyle::State_Selected;
		bool hover = option.state & QStyle::State_MouseOver;

		if (selected || hover) {
			QColor bg = pal.color(QPalette::Highlight);
			bg.setAlpha(selected ? 110 : 45);
			QPainterPath card;
			card.addRoundedRect(r, 10, 10);
			painter->fillPath(card, bg);
		}

		// cover
		QRect coverRect(r.left() + (r.width() - m_size) / 2, r.top() + 6, m_size, m_size);
		QPixmap cover = index.data(LibraryModel::CoverRole).value<QPixmap>();
		if (!cover.isNull()) {
			qint64 key = cover.cacheKey();
			QPixmap scaled = m_scaled.value(key);
			qreal dpr = painter->device() ? painter->device()->devicePixelRatioF() : 1.0;
			int px = qRound(m_size * dpr);
			if (scaled.isNull() || scaled.width() != px) {
				scaled = cover.scaled(px, px, Qt::KeepAspectRatio, Qt::SmoothTransformation);
				scaled.setDevicePixelRatio(dpr);
				if (m_scaled.size() > 600) {
					m_scaled.clear();
				}
				m_scaled.insert(key, scaled);
			}
			painter->drawPixmap(coverRect, scaled);
		}

		// title (up to two lines) + subtitle
		QFontMetrics fm(option.font);
		QRect textRect(r.left() + 4, coverRect.bottom() + 6, r.width() - 8, fm.height() * 2);
		QString title = index.data(Qt::DisplayRole).toString();
		// the selection background is translucent, so normal text colour reads best
		painter->setPen(pal.color(QPalette::Text));
		QFont tf = option.font;
		tf.setBold(true);
		painter->setFont(tf);
		QFontMetrics tfm(tf);
		QString line1, line2;
		splitTwoLines(tfm, title, textRect.width(), line1, line2);
		painter->drawText(QRect(textRect.left(), textRect.top(), textRect.width(), fm.height()), Qt::AlignHCenter | Qt::AlignVCenter, line1);
		if (!line2.isEmpty()) {
			painter->drawText(QRect(textRect.left(), textRect.top() + fm.height(), textRect.width(), fm.height()), Qt::AlignHCenter | Qt::AlignVCenter, line2);
		}

		painter->setFont(option.font);
		QColor sub = pal.color(QPalette::Text);
		sub.setAlpha(150);
		painter->setPen(sub);
		QString subtitle = fm.elidedText(index.data(LibraryModel::SubtitleRole).toString(), Qt::ElideRight, textRect.width());
		painter->drawText(QRect(textRect.left(), textRect.top() + fm.height() * 2, textRect.width(), fm.height()), Qt::AlignHCenter | Qt::AlignVCenter, subtitle);

		if (option.state & QStyle::State_HasFocus && selected) {
			QPen pen(pal.color(QPalette::Highlight));
			pen.setWidth(2);
			painter->setPen(pen);
			painter->setBrush(Qt::NoBrush);
			painter->drawRoundedRect(QRectF(r).adjusted(1, 1, -1, -1), 10, 10);
		}
		painter->restore();
	}

private:
	static void splitTwoLines(const QFontMetrics& fm, const QString& text, int width, QString& l1, QString& l2) {
		if (fm.horizontalAdvance(text) <= width) {
			l1 = text;
			l2.clear();
			return;
		}
		// break at the last space that fits on the first line
		QStringList words = text.split(' ');
		QString cur;
		int i = 0;
		for (; i < words.size(); ++i) {
			QString next = cur.isEmpty() ? words[i] : cur + ' ' + words[i];
			if (fm.horizontalAdvance(next) > width && !cur.isEmpty()) {
				break;
			}
			cur = next;
		}
		l1 = fm.elidedText(cur, Qt::ElideRight, width);
		l2 = fm.elidedText(QStringList(words.mid(i)).join(' '), Qt::ElideRight, width);
	}

	int m_size = 150;
	mutable QHash<qint64, QPixmap> m_scaled;
};

}

LibraryController::LibraryController(QWidget* parent, const QString& path, ConfigController* config)
	: QWidget(parent)
	, m_config(config)
{
	if (!path.isNull()) {
		// This can return NULL if the library is already open
		m_library = std::shared_ptr<mLibrary>(mLibraryLoad(path.toUtf8().constData()), mLibraryDestroy);
	}
	if (!m_library) {
		m_library = std::shared_ptr<mLibrary>(mLibraryCreateEmpty(), mLibraryDestroy);
	}

	mLibraryAttachGameDB(m_library.get(), GBAApp::app()->gameDB());

	// The toolbar, covers and editing are only for the main library, not for
	// the archive inspector (which also uses this class).
	m_enhanced = m_config && !path.isNull();

	auto* layout = new QVBoxLayout(this);
	layout->setContentsMargins(0, 0, 0, 0);
	layout->setSpacing(0);
	if (m_enhanced) {
		m_toolbar = new QWidget(this);
		layout->addWidget(m_toolbar);
	}
	m_stack = new QStackedWidget(this);
	layout->addWidget(m_stack, 1);

	m_libraryModel = new LibraryModel(this);

	m_treeView = new QTreeView(m_stack);
	m_stack->addWidget(m_treeView);
	m_treeModel = new LibraryFilterModel(this);
	m_treeModel->setSourceModel(m_libraryModel);
	m_treeModel->setSortRole(Qt::EditRole);
	m_treeModel->setSortCaseSensitivity(Qt::CaseInsensitive);
	m_treeModel->setSortLocaleAware(true);
	m_treeModel->setRecursiveFilteringEnabled(true);
	m_treeView->setModel(m_treeModel);
	m_treeView->setSortingEnabled(true);
	m_treeView->setAlternatingRowColors(true);

	m_listView = new QListView(m_stack);
	m_stack->addWidget(m_listView);
	m_listModel = new LibraryFilterModel(this);
	m_listModel->setSourceModel(m_libraryModel);
	m_listModel->setSortRole(Qt::EditRole);
	m_listModel->setSortCaseSensitivity(Qt::CaseInsensitive);
	m_listModel->setSortLocaleAware(true);
	m_listModel->setRecursiveFilteringEnabled(true);
	m_listView->setModel(m_listModel);

	QObject::connect(m_treeView, &QAbstractItemView::activated, this, &LibraryController::startGame);
	QObject::connect(m_listView, &QAbstractItemView::activated, this, &LibraryController::startGame);
	QObject::connect(m_treeView->header(), &QHeaderView::sortIndicatorChanged, this, &LibraryController::sortChanged);

	m_expandThrottle.setInterval(100);
	m_expandThrottle.setSingleShot(true);
	QObject::connect(&m_expandThrottle, &QTimer::timeout, this, qOverload<>(&LibraryController::resizeTreeView));
	QObject::connect(m_libraryModel, &QAbstractItemModel::modelReset, &m_expandThrottle, qOverload<>(&QTimer::start));
	QObject::connect(m_libraryModel, &QAbstractItemModel::rowsInserted, &m_expandThrottle, qOverload<>(&QTimer::start));

	if (m_enhanced) {
		m_art = new LibraryArt(m_config, this);
		m_libraryModel->setMetadataProvider(m_art);
		connect(m_art, &LibraryArt::entryChanged, m_libraryModel, &LibraryModel::notifyEntryChanged);
		connect(m_art, &LibraryArt::allChanged, m_libraryModel, &LibraryModel::notifyAllChanged);
		connect(m_art, &LibraryArt::downloadProgress, this, [this](int done, int total, int found) {
			m_downloadText = tr("Covers %1/%2").arg(done).arg(total);
			m_downloadTip = tr("Downloading covers: %1 of %2 checked, %3 found").arg(done).arg(total).arg(found);
			updateStatus();
		});
		connect(m_art, &LibraryArt::downloadFinished, this, [this](int found, int missing, int failed) {
			m_downloadText = failed ? tr("Covers: no connection?") : tr("+%n cover(s)", nullptr, found);
			m_downloadTip = tr("Covers: %1 downloaded, %2 not found in the database").arg(found).arg(missing);
			if (failed) {
				m_downloadTip += tr(", %1 could not be downloaded (no connection?)").arg(failed);
			}
			updateStatus();
			QTimer::singleShot(8000, this, [this]() {
				if (!m_art->downloading()) {
					m_downloadText.clear();
					m_downloadTip.clear();
					updateStatus();
				}
			});
		});

		QVariant gridSize = m_config->getQtOption("gridSize", "library");
		if (gridSize.isValid()) {
			m_gridSize = qBound(80, gridSize.toInt(), 300);
		}
		QVariant listSize = m_config->getQtOption("listIconSize", "library");
		if (listSize.isValid()) {
			m_listIconSize = qBound(16, listSize.toInt(), 128);
		}

		m_gridDelegate = new LibraryGridDelegate(this);
		m_gridDelegate->setCoverSize(m_gridSize);

		m_listView->setResizeMode(QListView::Adjust);
		m_listView->setMovement(QListView::Static);
		m_listView->setUniformItemSizes(true);
		m_listView->setMouseTracking(true);
		m_listView->setSelectionRectVisible(false);
		m_treeView->setUniformRowHeights(true);

		for (QAbstractItemView* view : {static_cast<QAbstractItemView*>(m_treeView), static_cast<QAbstractItemView*>(m_listView)}) {
			view->setContextMenuPolicy(Qt::CustomContextMenu);
			connect(view, &QWidget::customContextMenuRequested, this, &LibraryController::showContextMenu);
		}

		// Column order: Name, Publisher, Region, Platform, Size, CRC32, Location
		QHeaderView* header = m_treeView->header();
		header->moveSection(header->visualIndex(LibraryModel::COL_PUBLISHER), 1);
		header->moveSection(header->visualIndex(LibraryModel::COL_REGION), 2);
		header->moveSection(header->visualIndex(LibraryModel::COL_LOCATION), LibraryModel::MAX_COLUMN);
		header->setStretchLastSection(true);
		header->setMinimumSectionSize(40);
		header->resizeSection(LibraryModel::COL_NAME, 300);
		header->resizeSection(LibraryModel::COL_PUBLISHER, 130);
		header->resizeSection(LibraryModel::COL_REGION, 100);
		header->resizeSection(LibraryModel::COL_PLATFORM, 65);
		header->resizeSection(LibraryModel::COL_SIZE, 75);
		header->resizeSection(LibraryModel::COL_CRC32, 75);
		header->resizeSection(LibraryModel::COL_LOCATION, 200);

		auto* editShortcut = new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_E), this);
		editShortcut->setContext(Qt::WidgetWithChildrenShortcut);
		connect(editShortcut, &QShortcut::activated, this, &LibraryController::editSelected);
		// typing while the games have focus goes to the search box
		m_treeView->installEventFilter(this);
		m_listView->installEventFilter(this);

		buildToolbar(m_toolbar);

		for (QAbstractItemModel* model : {static_cast<QAbstractItemModel*>(m_treeModel), static_cast<QAbstractItemModel*>(m_listModel)}) {
			connect(model, &QAbstractItemModel::rowsInserted, this, &LibraryController::updateStatus);
			connect(model, &QAbstractItemModel::rowsRemoved, this, &LibraryController::updateStatus);
			connect(model, &QAbstractItemModel::modelReset, this, &LibraryController::updateStatus);
		}
	}

	if (!m_enhanced) {
		m_treeView->setColumnHidden(LibraryModel::COL_PUBLISHER, true);
		m_treeView->setColumnHidden(LibraryModel::COL_REGION, true);
	}

	QVariant librarySort, librarySortOrder;
	if (m_config) {
		LibraryStyle libraryStyle = LibraryStyle(m_config->getOption("libraryStyle", int(LibraryStyle::STYLE_LIST)).toInt());
		updateViewStyle(libraryStyle);
		librarySort = m_config->getQtOption("librarySort");
		librarySortOrder = m_config->getQtOption("librarySortOrder");
	} else {
		updateViewStyle(LibraryStyle::STYLE_LIST);
	}

	if (librarySort.isNull() || !librarySort.canConvert<int>()) {
		librarySort = 0;
	}

	if (librarySortOrder.isNull() || !librarySortOrder.canConvert<Qt::SortOrder>()) {
		librarySortOrder = Qt::AscendingOrder;
	}

	m_treeModel->sort(librarySort.toInt(), librarySortOrder.value<Qt::SortOrder>());
	m_listModel->sort(0, Qt::AscendingOrder);
	refresh();
}

LibraryController::~LibraryController() {
}

// ---------------------------------------------------------------- toolbar

void LibraryController::buildToolbar(QWidget* bar) {
	// Two compact rows so it still fits mGBA's small default window:
	//   [ search ........................ ] [ status ]
	//   [Grid][Icons][List][Folders]  Size [---]   [Covers v] [Add folder...]
	auto* rows = new QVBoxLayout(bar);
	rows->setContentsMargins(6, 6, 6, 4);
	rows->setSpacing(4);
	auto* row1 = new QHBoxLayout();
	auto* row2 = new QHBoxLayout();
	row1->setSpacing(6);
	row2->setSpacing(2);
	rows->addLayout(row1);
	rows->addLayout(row2);

	m_search = new QLineEdit(bar);
	m_search->setPlaceholderText(tr("Search games..."));
	m_search->setToolTip(tr("Search by title, publisher, region or file name. You can also just start typing."));
	m_search->setClearButtonEnabled(true);
	m_search->setMinimumWidth(150);
	connect(m_search, &QLineEdit::textChanged, this, &LibraryController::filterChanged);
	connect(m_search, &QLineEdit::returnPressed, this, [this]() {
		if (m_currentView && m_currentView->currentIndex().isValid()
		    && m_currentView->currentIndex().data(LibraryModel::IsGameRole).toBool()) {
			emit startGame();
		}
	});
	m_search->installEventFilter(this);
	row1->addWidget(m_search, 1);

	m_status = new QLabel(bar);
	m_status->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred);
	row1->addWidget(m_status);

	const QString styleNames[4] = { tr("List"), tr("Folders"), tr("Grid"), tr("Icons") };
	const QString styleTips[4] = {
		tr("Detailed list"),
		tr("List grouped by folder"),
		tr("Cover grid"),
		tr("Compact list with covers"),
	};
	const LibraryStyle order[4] = { LibraryStyle::STYLE_GRID, LibraryStyle::STYLE_ICON, LibraryStyle::STYLE_LIST, LibraryStyle::STYLE_TREE };
	for (LibraryStyle style : order) {
		int i = static_cast<int>(style);
		auto* b = new QToolButton(bar);
		b->setText(styleNames[i]);
		b->setToolTip(styleTips[i]);
		b->setCheckable(true);
		b->setAutoRaise(true);
		connect(b, &QToolButton::clicked, this, [this, style]() { requestViewStyle(style); });
		m_styleButtons[i] = b;
		row2->addWidget(b);
	}

	row2->addSpacing(8);
	m_sizeSlider = new QSlider(Qt::Horizontal, bar);
	m_sizeSlider->setToolTip(tr("Picture size"));
	m_sizeSlider->setMinimumWidth(50);
	m_sizeSlider->setMaximumWidth(110);
	connect(m_sizeSlider, &QSlider::valueChanged, this, &LibraryController::sizeChanged);
	row2->addWidget(m_sizeSlider, 1);
	row2->addSpacing(8);

	// Covers menu: picture type, downloading
	m_downloadButton = new QToolButton(bar);
	m_downloadButton->setText(tr("Covers"));
	m_downloadButton->setToolTip(tr("Pictures shown for each game"));
	m_downloadButton->setPopupMode(QToolButton::InstantPopup);
	m_downloadButton->setAutoRaise(true);
	auto* menu = new QMenu(m_downloadButton);
	menu->addSection(tr("Show"));
	auto* kindGroup = new QActionGroup(menu);
	const QString kindNames[3] = { tr("Box art"), tr("Title screen"), tr("Gameplay screenshot") };
	for (int k = 0; k < 3; ++k) {
		QAction* a = menu->addAction(kindNames[k]);
		a->setCheckable(true);
		a->setChecked(static_cast<int>(m_art->kind()) == k);
		kindGroup->addAction(a);
		connect(a, &QAction::triggered, this, [this, k]() {
			m_art->setKind(static_cast<LibraryArt::Kind>(k));
			if (m_art->autoDownload()) {
				downloadMissing();
			}
		});
	}
	menu->addSection(tr("Download (libretro thumbnails)"));
	menu->addAction(tr("Download missing pictures"), this, &LibraryController::downloadMissing);
	menu->addAction(tr("Download again for all games"), this, &LibraryController::downloadAll);
	QAction* autoAct = menu->addAction(tr("Download automatically"));
	autoAct->setCheckable(true);
	autoAct->setChecked(m_art->autoDownload());
	connect(autoAct, &QAction::toggled, m_art, &LibraryArt::setAutoDownload);
	menu->addAction(tr("Stop downloading"), m_art, &LibraryArt::cancelDownloads);
	m_downloadButton->setMenu(menu);
	row2->addWidget(m_downloadButton);

	auto* addBtn = new QToolButton(bar);
	addBtn->setText(tr("Add folder..."));
	addBtn->setToolTip(tr("Add a folder of games to the library"));
	addBtn->setAutoRaise(true);
	connect(addBtn, &QToolButton::clicked, this, &LibraryController::addFolder);
	row2->addWidget(addBtn);
}

bool LibraryController::eventFilter(QObject* obj, QEvent* event) {
	// arrow keys in the search box move through the games
	if (obj == m_search && event->type() == QEvent::KeyPress && m_currentView) {
		auto* ke = static_cast<QKeyEvent*>(event);
		switch (ke->key()) {
		case Qt::Key_Up:
		case Qt::Key_Down:
		case Qt::Key_PageUp:
		case Qt::Key_PageDown:
			QApplication::sendEvent(m_currentView, event);
			return true;
		case Qt::Key_E:
			if (ke->modifiers() & Qt::ControlModifier) {
				editSelected();
				return true;
			}
			break;
		default:
			break;
		}
	}
	if ((obj == m_treeView || obj == m_listView) && event->type() == QEvent::KeyPress && m_search) {
		auto* ke = static_cast<QKeyEvent*>(event);
		bool plain = !(ke->modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier));
		QString text = ke->text();
		if (plain && !text.isEmpty() && text.at(0).isPrint() && !text.at(0).isSpace()) {
			m_search->setFocus();
			QApplication::sendEvent(m_search, event);
			return true;
		}
		if (ke->key() == Qt::Key_Backspace && !m_search->text().isEmpty()) {
			m_search->setFocus();
			m_search->backspace();
			return true;
		}
	}
	return QWidget::eventFilter(obj, event);
}

void LibraryController::requestViewStyle(LibraryStyle style) {
	// Go through the config so the setting in the Settings window stays in sync
	if (m_config) {
		m_config->setOption("libraryStyle", static_cast<int>(style));
		m_config->updateOption("libraryStyle");
	}
	setViewStyle(style);
}

void LibraryController::sizeChanged(int value) {
	if (!m_enhanced) {
		return;
	}
	if (m_currentStyle == LibraryStyle::STYLE_GRID) {
		m_gridSize = value;
		m_config->setQtOption("gridSize", value, "library");
	} else {
		m_listIconSize = value;
		m_config->setQtOption("listIconSize", value, "library");
	}
	applyIconSize();
}

void LibraryController::applyIconSize() {
	if (!m_enhanced) {
		return;
	}
	if (m_currentStyle == LibraryStyle::STYLE_GRID) {
		m_gridDelegate->setCoverSize(m_gridSize);
		m_listView->setIconSize(QSize(m_gridSize, m_gridSize));
		// force a relayout with the new item size
		m_listView->setGridSize(QSize());
		m_listView->doItemsLayout();
	} else {
		QSize s(m_listIconSize, m_listIconSize);
		m_treeView->setIconSize(s);
		if (m_currentStyle == LibraryStyle::STYLE_ICON) {
			m_listView->setIconSize(s);
			m_listView->doItemsLayout();
		}
	}
}

void LibraryController::filterChanged(const QString& text) {
	QStringList words = foldForSearch(text).split(' ', Qt::SkipEmptyParts);
	static_cast<LibraryFilterModel*>(m_treeModel)->setWords(words);
	static_cast<LibraryFilterModel*>(m_listModel)->setWords(words);
	if (m_currentStyle == LibraryStyle::STYLE_TREE) {
		m_treeView->expandAll();
	}
	// keep something selected so Enter starts a game
	if (m_currentView && !m_currentView->currentIndex().isValid()) {
		QAbstractItemModel* model = m_currentView->model();
		QModelIndex first = model->index(0, 0);
		if (first.isValid() && !first.data(LibraryModel::IsGameRole).toBool()) {
			first = model->index(0, 0, first);
		}
		if (first.isValid()) {
			m_currentView->setCurrentIndex(first);
		}
	}
	updateStatus();
}

void LibraryController::updateStatus() {
	if (!m_status) {
		return;
	}
	int total = m_libraryModel->allEntries().size();
	int shown = visibleEntries().size();
	QString text;
	if (shown == total) {
		text = tr("%n game(s)", nullptr, total);
	} else {
		text = tr("%1 of %2 games").arg(shown).arg(total);
	}
	if (!m_downloadText.isEmpty()) {
		text = m_downloadText + "  \u00B7  " + text;
	}
	m_status->setText(text);
	m_status->setToolTip(m_downloadTip);
}

QList<LibraryEntry> LibraryController::visibleEntries() const {
	QList<LibraryEntry> out;
	QSortFilterProxyModel* model = (m_currentStyle == LibraryStyle::STYLE_TREE || m_currentStyle == LibraryStyle::STYLE_LIST) ? m_treeModel : m_listModel;
	std::function<void(const QModelIndex&)> walk = [&](const QModelIndex& parent) {
		for (int i = 0; i < model->rowCount(parent); ++i) {
			QModelIndex idx = model->index(i, 0, parent);
			if (idx.data(LibraryModel::IsGameRole).toBool()) {
				out.append(m_libraryModel->entry(idx.data(LibraryModel::FullPathRole).toString()));
			} else {
				walk(idx);
			}
		}
	};
	walk(QModelIndex());
	return out;
}

void LibraryController::addFolder() {
	QString dir = GBAApp::app()->getOpenDirectoryName(this, tr("Select folder"));
	if (!dir.isEmpty()) {
		addDirectory(dir);
	}
}

void LibraryController::downloadMissing() {
	if (m_art) {
		m_art->download(m_libraryModel->allEntries(), false);
	}
}

void LibraryController::downloadAll() {
	if (m_art) {
		m_art->download(m_libraryModel->allEntries(), true);
	}
}

// ---------------------------------------------------------------- context menu & editing

void LibraryController::showContextMenu(const QPoint& pos) {
	if (!m_currentView) {
		return;
	}
	QModelIndex idx = m_currentView->indexAt(pos);
	if (!idx.isValid() || !idx.data(LibraryModel::IsGameRole).toBool()) {
		return;
	}
	m_currentView->setCurrentIndex(idx);
	LibraryEntry entry = selectedEntry();
	if (entry.isNull()) {
		return;
	}

	QMenu menu(this);
	QAction* play = menu.addAction(tr("Play"));
	menu.setDefaultAction(play);
	menu.addSeparator();
	QAction* edit = menu.addAction(tr("Edit info..."));
	edit->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_E));
	QAction* image = menu.addAction(tr("Choose image..."));
	QAction* clearImage = nullptr;
	if (!m_art->customImage(entry).isNull()) {
		clearImage = menu.addAction(tr("Remove chosen image"));
	}
	QAction* redownload = menu.addAction(tr("Download cover again"));
	menu.addSeparator();
	QAction* folder = menu.addAction(tr("Open containing folder"));
	QAction* copy = menu.addAction(tr("Copy path"));

	QAction* chosen = menu.exec(m_currentView->viewport()->mapToGlobal(pos));
	if (!chosen) {
		return;
	}
	if (chosen == play) {
		emit startGame();
	} else if (chosen == edit) {
		editSelected();
	} else if (chosen == image) {
		QString file = QFileDialog::getOpenFileName(this, tr("Choose image"), QString(),
		    tr("Images (*.png *.jpg *.jpeg *.bmp *.gif *.webp)"));
		if (!file.isEmpty()) {
			QImage img(file);
			if (img.isNull()) {
				QMessageBox::warning(this, tr("Library"), tr("Could not open that image."));
			} else {
				m_art->setCustomImage(entry, img);
			}
		}
	} else if (clearImage && chosen == clearImage) {
		m_art->clearCustomImage(entry);
	} else if (chosen == redownload) {
		m_art->download({entry}, true);
	} else if (chosen == folder) {
		QDesktopServices::openUrl(QUrl::fromLocalFile(entry.base));
	} else if (chosen == copy) {
		QApplication::clipboard()->setText(QDir::toNativeSeparators(entry.fullpath));
	}
}

void LibraryController::editSelected() {
	if (!m_art) {
		return;
	}
	LibraryEntry entry = selectedEntry();
	if (entry.isNull()) {
		return;
	}
	QJsonObject o = m_art->overrides(entry);

	QDialog dlg(this);
	dlg.setWindowTitle(tr("Edit game info"));
	dlg.setMinimumWidth(480);
	auto* layout = new QVBoxLayout(&dlg);

	auto* where = new QLabel(QDir::toNativeSeparators(entry.fullpath), &dlg);
	where->setWordWrap(true);
	where->setStyleSheet("color: gray;");
	layout->addWidget(where);

	auto* form = new QFormLayout();
	auto makeEdit = [&](const char* field, const QString& original) {
		auto* le = new QLineEdit(&dlg);
		le->setPlaceholderText(original);
		le->setText(o.contains(field) ? o.value(field).toString() : original);
		le->setClearButtonEnabled(true);
		return le;
	};
	QString origTitle = m_art->originalTitle(entry);
	QString origPublisher = m_art->originalPublisher(entry);
	QString origRegion = m_art->originalRegion(entry);
	QLineEdit* edTitle = makeEdit("title", origTitle);
	QLineEdit* edPublisher = makeEdit("publisher", origPublisher);
	QLineEdit* edRegion = makeEdit("region", origRegion);
	form->addRow(tr("Title:"), edTitle);
	form->addRow(tr("Publisher:"), edPublisher);
	form->addRow(tr("Region:"), edRegion);

	// picture
	QImage custom = m_art->customImage(entry);
	QImage pending = custom;
	bool clearCustom = false;
	auto* preview = new QLabel(&dlg);
	preview->setFixedSize(128, 128);
	preview->setAlignment(Qt::AlignCenter);
	preview->setFrameShape(QFrame::StyledPanel);
	auto updatePreview = [&]() {
		QImage shown = pending;
		if (shown.isNull()) {
			shown = m_art->downloadedImage(entry);
		}
		if (shown.isNull()) {
			preview->setPixmap(m_art->cover(entry).scaled(120, 120, Qt::KeepAspectRatio, Qt::SmoothTransformation));
		} else {
			preview->setPixmap(QPixmap::fromImage(shown.scaled(120, 120, Qt::KeepAspectRatio, Qt::SmoothTransformation)));
		}
	};
	updatePreview();
	auto* imgButtons = new QVBoxLayout();
	auto* btnChoose = new QPushButton(tr("Choose image..."), &dlg);
	auto* btnClear = new QPushButton(tr("Use downloaded cover"), &dlg);
	btnClear->setEnabled(!custom.isNull());
	imgButtons->addWidget(btnChoose);
	imgButtons->addWidget(btnClear);
	imgButtons->addStretch(1);
	auto* imgRow = new QHBoxLayout();
	imgRow->addWidget(preview);
	imgRow->addLayout(imgButtons);
	imgRow->addStretch(1);
	form->addRow(tr("Picture:"), imgRow);
	layout->addLayout(form);

	connect(btnChoose, &QPushButton::clicked, &dlg, [&]() {
		QString file = QFileDialog::getOpenFileName(&dlg, tr("Choose image"), QString(),
		    tr("Images (*.png *.jpg *.jpeg *.bmp *.gif *.webp)"));
		if (file.isEmpty()) {
			return;
		}
		QImage img(file);
		if (img.isNull()) {
			QMessageBox::warning(&dlg, tr("Library"), tr("Could not open that image."));
			return;
		}
		pending = img;
		clearCustom = false;
		btnClear->setEnabled(true);
		updatePreview();
	});
	connect(btnClear, &QPushButton::clicked, &dlg, [&]() {
		pending = QImage();
		clearCustom = true;
		btnClear->setEnabled(false);
		updatePreview();
	});

	auto* hint = new QLabel(tr("Empty fields go back to the original data. The ROM file is never modified."), &dlg);
	hint->setWordWrap(true);
	hint->setStyleSheet("color: gray;");
	layout->addWidget(hint);

	auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
	QPushButton* restore = buttons->addButton(tr("Restore original"), QDialogButtonBox::ResetRole);
	restore->setEnabled(!o.isEmpty() || !custom.isNull());
	layout->addWidget(buttons);
	connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
	connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
	bool restoreAll = false;
	connect(restore, &QPushButton::clicked, &dlg, [&]() {
		restoreAll = true;
		dlg.accept();
	});

	if (dlg.exec() != QDialog::Accepted) {
		return;
	}

	QString path = entry.fullpath;
	if (restoreAll) {
		m_art->setOverrides(entry, QJsonObject());
		m_art->clearCustomImage(entry);
	} else {
		QJsonObject n;
		auto store = [&](const char* field, QLineEdit* le, const QString& original) {
			QString v = le->text().trimmed();
			if (!v.isEmpty() && v != original) {
				n.insert(field, v);
			}
		};
		store("title", edTitle, origTitle);
		store("publisher", edPublisher, origPublisher);
		store("region", edRegion, origRegion);
		m_art->setOverrides(entry, n);
		if (clearCustom) {
			m_art->clearCustomImage(entry);
		} else if (!pending.isNull() && pending != custom) {
			m_art->setCustomImage(entry, pending);
		}
	}
	// re-sort/filter with the new title
	m_treeModel->invalidate();
	m_listModel->invalidate();
	selectEntry(path);
}

// ---------------------------------------------------------------- original behaviour

void LibraryController::setViewStyle(LibraryStyle newStyle) {
	if (m_currentStyle == newStyle && m_currentView) {
		return;
	}
	updateViewStyle(newStyle);
}

void LibraryController::updateViewStyle(LibraryStyle newStyle) {
	QString selected;
	if (m_currentView) {
		QModelIndex selectedIndex = m_currentView->selectionModel()->currentIndex();
		if (selectedIndex.isValid()) {
			selected = selectedIndex.data(LibraryModel::FullPathRole).toString();
		}
	}

	m_currentStyle = newStyle;
	m_libraryModel->setTreeMode(newStyle == LibraryStyle::STYLE_TREE);

	QAbstractItemView* newView = m_listView;
	if (newStyle == LibraryStyle::STYLE_LIST || newStyle == LibraryStyle::STYLE_TREE) {
		newView = m_treeView;
	}

	if (m_enhanced) {
		if (newStyle == LibraryStyle::STYLE_GRID) {
			m_listView->setViewMode(QListView::IconMode);
			m_listView->setItemDelegate(m_gridDelegate);
			m_listView->setSpacing(4);
			m_listView->setWordWrap(true);
		} else {
			m_listView->setViewMode(QListView::ListMode);
			m_listView->setItemDelegate(new QStyledItemDelegate(m_listView));
			m_listView->setSpacing(1);
		}
		// QListView resets these when the view mode changes
		m_listView->setMovement(QListView::Static);
		m_listView->setResizeMode(QListView::Adjust);
		m_listView->setDragEnabled(false);

		for (int i = 0; i < 4; ++i) {
			if (m_styleButtons[i]) {
				m_styleButtons[i]->setChecked(i == static_cast<int>(newStyle));
			}
		}
		if (m_sizeSlider) {
			QSignalBlocker block(m_sizeSlider);
			if (newStyle == LibraryStyle::STYLE_GRID) {
				m_sizeSlider->setRange(80, 300);
				m_sizeSlider->setValue(m_gridSize);
			} else {
				m_sizeSlider->setRange(16, 128);
				m_sizeSlider->setValue(m_listIconSize);
			}
		}
		m_currentView = newView;
		applyIconSize();
	}

	m_stack->setCurrentWidget(newView);
	m_currentView = newView;
	selectEntry(selected);
	updateStatus();
}

void LibraryController::sortChanged(int column, Qt::SortOrder order) {
	if (m_config) {
		m_config->setQtOption("librarySort", column);
		m_config->setQtOption("librarySortOrder", order);
	}
}

void LibraryController::selectEntry(const QString& fullpath) {
	if (!m_currentView) {
		return;
	}
	QModelIndex index = m_libraryModel->index(fullpath);

	// If the model is proxied in the current view, map the index to the proxy
	QAbstractProxyModel* proxy = qobject_cast<QAbstractProxyModel*>(m_currentView->model());
	if (proxy) {
		index = proxy->mapFromSource(index);
	}

	if (index.isValid()) {
		m_currentView->selectionModel()->setCurrentIndex(index, QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Current);
		m_currentView->scrollTo(index);
	}
}

LibraryEntry LibraryController::selectedEntry() {
	if (!m_currentView) {
		return {};
	}
	QModelIndex index = m_currentView->selectionModel()->currentIndex();
	if (!index.isValid()) {
		return {};
	}
	QString fullpath = index.data(LibraryModel::FullPathRole).toString();
	return m_libraryModel->entry(fullpath);
}

VFile* LibraryController::selectedVFile() {
	LibraryEntry entry = selectedEntry();
	if (!entry.isNull()) {
		mLibraryEntry libentry = {0};
		QByteArray baseUtf8(entry.base.toUtf8());
		QByteArray filenameUtf8(entry.filename.toUtf8());
		libentry.base = baseUtf8.constData();
		libentry.filename = filenameUtf8.constData();
		libentry.platform = mPLATFORM_NONE;
		libentry.platformModels = M_LIBRARY_MODEL_UNKNOWN;
		return mLibraryOpenVFile(m_library.get(), &libentry);
	} else {
		return nullptr;
	}
}

QPair<QString, QString> LibraryController::selectedPath() {
	LibraryEntry entry = selectedEntry();
	if (!entry.isNull()) {
		return qMakePair(QString(entry.base), QString(entry.filename));
	} else {
		return qMakePair(QString(), QString());
	}
}

void LibraryController::addDirectory(const QString& dir, bool recursive) {
	// The worker thread temporarily owns the library
	std::shared_ptr<mLibrary> library = m_library;
	m_libraryJob = GBAApp::app()->submitWorkerJob(std::bind(&LibraryController::loadDirectory, this, dir, recursive), this, [this, library]() {
		refresh();
	});
}

void LibraryController::clear() {
	if (m_libraryJob > 0) {
		return;
	}

	mLibraryClear(m_library.get());
	refresh();
}

void LibraryController::refresh() {
	if (m_libraryJob > 0) {
		return;
	}

	setDisabled(true);

	QSet<QString> removedEntries(qListToSet(m_knownGames.keys()));
	QList<LibraryEntry> updatedEntries;
	QList<LibraryEntry> newEntries;

	mLibraryListing listing;
	mLibraryListingInit(&listing, 0);
	mLibraryGetEntries(m_library.get(), &listing, 0, 0, nullptr);
	for (size_t i = 0; i < mLibraryListingSize(&listing); i++) {
		const mLibraryEntry* entry = mLibraryListingGetConstPointer(&listing, i);
		uint64_t checkHash = LibraryEntry::checkHash(entry);
		QString fullpath = QStringLiteral("%1/%2").arg(entry->base, entry->filename);
		if (!m_knownGames.contains(fullpath)) {
			newEntries.append(entry);
		} else if (checkHash != m_knownGames[fullpath]) {
			updatedEntries.append(entry);
		}
		removedEntries.remove(fullpath);
		m_knownGames[fullpath] = checkHash;
	}

	// Check for entries that were removed
	for (const QString& path : removedEntries) {
		m_knownGames.remove(path);
	}

	m_libraryModel->removeEntries(removedEntries.values());
	m_libraryModel->updateEntries(updatedEntries);
	m_libraryModel->addEntries(newEntries);

	for (size_t i = 0; i < mLibraryListingSize(&listing); ++i) {
		mLibraryEntryFree(mLibraryListingGetPointer(&listing, i));
	}
	mLibraryListingDeinit(&listing);

	setDisabled(false);
	selectLastBootedGame();
	updateStatus();

	if (m_art && m_art->autoDownload() && (!newEntries.isEmpty() || !updatedEntries.isEmpty())) {
		m_art->download(newEntries + updatedEntries, false);
	}
	emit doneLoading();
}

void LibraryController::selectLastBootedGame() {
	if (!m_config || m_config->getMRU().isEmpty()) {
		return;
	}
	const QString lastfile = m_config->getMRU().first();
	if (m_knownGames.contains(lastfile)) {
		selectEntry(lastfile);
	}
}

void LibraryController::loadDirectory(const QString& dir, bool recursive) {
	// This class can get deleted during this function (sigh) so we need to hold onto this
	std::shared_ptr<mLibrary> library = m_library;
	qint64 libraryJob = m_libraryJob;
	mLibraryLoadDirectory(library.get(), dir.toUtf8().constData(), recursive);
	m_libraryJob.testAndSetOrdered(libraryJob, -1);
}

void LibraryController::setShowFilename(bool showFilename) {
	if (showFilename == m_showFilename) {
		return;
	}
	m_showFilename = showFilename;
	m_libraryModel->setShowFilename(m_showFilename);
	refresh();
}

void LibraryController::showEvent(QShowEvent*) {
	resizeTreeView(false);
}

void LibraryController::resizeEvent(QResizeEvent*) {
	resizeTreeView(false);
}

// This function automatically reallocates the horizontal space between the
// columns in the view in a useful way when the window is resized.
void LibraryController::resizeTreeView(bool expand) {
	// When new items are added to the model, make sure they are revealed.
	if (expand) {
		m_treeView->expandAll();
	}

	// The enhanced library uses fixed column widths with a stretching title
	if (m_enhanced) {
		return;
	}

	// Start off by asking the view how wide it thinks each column should be.
	int viewportWidth = m_treeView->viewport()->width();
	int totalWidth = m_treeView->header()->sectionSizeHint(LibraryModel::COL_CRC32);
	for (int column = 0; column < LibraryModel::COL_CRC32; column++) {
		totalWidth += m_treeView->columnWidth(column);
	}

	// If there would be empty space, ask the view to redistribute it.
	// The final column is set to fill any remaining width, so this
	// should (at least) fill the window.
	if (totalWidth < viewportWidth) {
		totalWidth = 0;
		for (int column = 0; column <= LibraryModel::COL_CRC32; column++) {
			m_treeView->resizeColumnToContents(column);
			totalWidth += m_treeView->columnWidth(column);
		}
	}

	// If the columns would be too wide for the view now, try shrinking the
	// "Location" column down to reduce horizontal scrolling, with a fixed
	// minimum width of 100px.
	if (totalWidth > viewportWidth) {
		int locationWidth = m_treeView->columnWidth(LibraryModel::COL_LOCATION);
		if (locationWidth > 100) {
			int newLocationWidth = m_treeView->viewport()->width() - (totalWidth - locationWidth);
			if (newLocationWidth < 100) {
				newLocationWidth = 100;
			}
			m_treeView->setColumnWidth(LibraryModel::COL_LOCATION, newLocationWidth);
		}
	}
}
