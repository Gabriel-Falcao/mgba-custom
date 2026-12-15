/* Copyright (c) 2014-2017 waddlesplash
 * Copyright (c) 2014-2020 Jeffrey Pfau
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */
#pragma once

#include <memory>

#include <QAtomicInteger>
#include <QHash>
#include <QList>
#include <QStackedWidget>
#include <QTimer>
#include <QWidget>

#include <mgba/core/library.h>

#include "LibraryEntry.h"

class QAbstractItemView;
class QActionGroup;
class QComboBox;
class QLabel;
class QLineEdit;
class QListView;
class QSlider;
class QSortFilterProxyModel;
class QToolButton;
class QTreeView;

namespace QGBA {

class ConfigController;
class LibraryArt;
class LibraryGridDelegate;
class LibraryModel;

enum class LibraryStyle {
	STYLE_LIST = 0,
	STYLE_TREE,
	STYLE_GRID,
	STYLE_ICON
};

class LibraryController final : public QWidget {
Q_OBJECT

public:
	LibraryController(QWidget* parent = nullptr, const QString& path = QString(),
	    ConfigController* config = nullptr);
	~LibraryController();

	LibraryStyle viewStyle() const { return m_currentStyle; }
	void setViewStyle(LibraryStyle newStyle);
	void setShowFilename(bool showFilename);

	void selectEntry(const QString& fullpath);
	LibraryEntry selectedEntry();
	VFile* selectedVFile();
	QPair<QString, QString> selectedPath();

	void selectLastBootedGame();

	void addDirectory(const QString& dir, bool recursive = true);

public slots:
	void clear();

signals:
	void startGame();
	void doneLoading();

private slots:
	void refresh();
	void sortChanged(int column, Qt::SortOrder order);
	inline void resizeTreeView() { resizeTreeView(true); }
	void resizeTreeView(bool expand);
	void filterChanged(const QString& text);
	void showContextMenu(const QPoint& pos);
	void editSelected();
	void addFolder();
	void downloadMissing();
	void downloadAll();
	void sizeChanged(int value);
	void updateStatus();

protected:
	bool eventFilter(QObject* obj, QEvent* event) override;
	void showEvent(QShowEvent*) override;
	void resizeEvent(QResizeEvent*) override;

private:
	void loadDirectory(const QString&, bool recursive = true); // Called on separate thread
	void updateViewStyle(LibraryStyle newStyle);
	void requestViewStyle(LibraryStyle newStyle);
	void buildToolbar(QWidget* bar);
	void applyIconSize();
	QList<LibraryEntry> visibleEntries() const;

	ConfigController* m_config = nullptr;
	std::shared_ptr<mLibrary> m_library;
	QAtomicInteger<qint64> m_libraryJob = -1;
	LibraryStyle m_currentStyle;
	QHash<QString, uint64_t> m_knownGames;

	LibraryModel* m_libraryModel;
	QSortFilterProxyModel* m_listModel;
	QSortFilterProxyModel* m_treeModel;
	QStackedWidget* m_stack;
	QListView* m_listView;
	QTreeView* m_treeView;
	QAbstractItemView* m_currentView = nullptr;
	bool m_showFilename = false;

	QTimer m_expandThrottle;

	// Enhanced library (main window only): toolbar, covers, editing
	bool m_enhanced = false;
	LibraryArt* m_art = nullptr;
	LibraryGridDelegate* m_gridDelegate = nullptr;
	QWidget* m_toolbar = nullptr;
	QLineEdit* m_search = nullptr;
	QToolButton* m_styleButtons[4] = {};
	QSlider* m_sizeSlider = nullptr;
	QComboBox* m_artKind = nullptr;
	QToolButton* m_downloadButton = nullptr;
	QLabel* m_status = nullptr;
	QString m_downloadText;
	QString m_downloadTip;
	int m_gridSize = 150;
	int m_listIconSize = 40;
};

}
