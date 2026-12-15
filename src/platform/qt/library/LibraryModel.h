/* Copyright (c) 2013-2022 Jeffrey Pfau
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */
#pragma once

#include <QAbstractItemModel>
#include <QIcon>
#include <QTreeView>

#include <mgba/core/library.h>

#include <memory>
#include <vector>

#include "library/LibraryEntry.h"

class QTreeView;
class LibraryModelTest;

namespace QGBA {

// Optional source of extra per-game data (cover art, user edits).
// Kept abstract so the model does not depend on the art/network code.
class LibraryMetadataProvider {
public:
	virtual ~LibraryMetadataProvider() = default;
	virtual QString title(const LibraryEntry& entry, bool showFilename) const = 0;
	virtual QString publisher(const LibraryEntry& entry) const = 0;
	virtual QString region(const LibraryEntry& entry) const = 0;
	virtual QIcon icon(const LibraryEntry& entry) const = 0;
	virtual QPixmap cover(const LibraryEntry& entry) const = 0;
	virtual bool edited(const LibraryEntry& entry) const = 0;
};

class LibraryModel final : public QAbstractItemModel {
Q_OBJECT

public:
	enum Columns {
		COL_NAME = 0,
		COL_LOCATION = 1,
		COL_PLATFORM = 2,
		COL_SIZE = 3,
		COL_CRC32 = 4,
		COL_PUBLISHER = 5,
		COL_REGION = 6,
		MAX_COLUMN = 6,
	};

	enum ItemDataRole {
		FullPathRole = Qt::UserRole + 1,
		CoverRole,       // QPixmap: cover art (or placeholder)
		SubtitleRole,    // QString: "GBA · USA" style line for the grid
		IsGameRole,      // bool: false for folder rows in tree mode
	};

	explicit LibraryModel(QObject* parent = nullptr);

	bool treeMode() const;
	void setTreeMode(bool tree);

	bool showFilename() const;
	void setShowFilename(bool show);

	void resetEntries(const QList<LibraryEntry>& items);
	void addEntries(const QList<LibraryEntry>& items);
	void updateEntries(const QList<LibraryEntry>& items);
	void removeEntries(const QList<QString>& items);

	QModelIndex index(const QString& game) const;
	QModelIndex index(int row, int column, const QModelIndex& parent = QModelIndex()) const override;
	QModelIndex parent(const QModelIndex& child) const override;

	int columnCount(const QModelIndex& parent = QModelIndex()) const override;
	int rowCount(const QModelIndex& parent = QModelIndex()) const override;
	QVariant data(const QModelIndex& index, int role = Qt::DisplayRole) const override;
	QVariant headerData(int section, Qt::Orientation orientation, int role = Qt::DisplayRole) const override;

	LibraryEntry entry(const QString& game) const;
	QList<LibraryEntry> allEntries() const;

	void setMetadataProvider(const LibraryMetadataProvider* provider);
	// Tell the views that the art or edited data of a game changed.
	void notifyEntryChanged(const QString& fullpath);
	void notifyAllChanged();

private:
	friend class ::LibraryModelTest;

	QModelIndex indexForPath(const QString& path);
	QModelIndex indexForPath(const QString& path) const;

	QVariant folderData(const QModelIndex& index, int role = Qt::DisplayRole) const;

	bool validateIndex(const QModelIndex& index) const;

	void addEntriesList(const QList<LibraryEntry>& items);
	void addEntriesTree(const QList<LibraryEntry>& items);
	void addEntryInternal(const LibraryEntry& item);

	bool m_treeMode;
	bool m_showFilename;
	const LibraryMetadataProvider* m_provider = nullptr;

	std::vector<std::unique_ptr<LibraryEntry>> m_games;
	QStringList m_pathOrder;
	QHash<QString, QList<const LibraryEntry*>> m_pathIndex;
	QHash<QString, int> m_gameIndex;
};

}
