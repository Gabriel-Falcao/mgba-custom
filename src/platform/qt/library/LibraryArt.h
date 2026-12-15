/* Copyright (c) 2026 mGBA contributors
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */
#pragma once

#include <QHash>
#include <QIcon>
#include <QImage>
#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QPixmap>
#include <QSet>
#include <QStringList>

#include "library/LibraryEntry.h"
#include "library/LibraryModel.h"

class QNetworkReply;

namespace QGBA {

class ConfigController;

// Cover art and user-edited metadata for the library.
//
// Covers come, in order of priority, from:
//   1. an image the user picked for the game,
//   2. art downloaded from the libretro thumbnail server (box art, title
//      screen or gameplay snapshot, matched by No-Intro name or file name),
//   3. a placeholder card with the platform logo.
//
// Everything is stored under <config dir>/library-art/. ROM files are never
// touched.
class LibraryArt : public QObject, public LibraryMetadataProvider {
Q_OBJECT

public:
	enum class Kind {
		BOXART = 0,
		TITLE = 1,
		SNAP = 2,
	};

	LibraryArt(ConfigController* config, QObject* parent = nullptr);
	~LibraryArt() override;

	// LibraryMetadataProvider
	QString title(const LibraryEntry& entry, bool showFilename) const override;
	QString publisher(const LibraryEntry& entry) const override;
	QString region(const LibraryEntry& entry) const override;
	QIcon icon(const LibraryEntry& entry) const override;
	QPixmap cover(const LibraryEntry& entry) const override;
	bool edited(const LibraryEntry& entry) const override;

	// Values read from the ROM / database, ignoring the user's edits.
	QString originalTitle(const LibraryEntry& entry) const;
	QString originalPublisher(const LibraryEntry& entry) const;
	QString originalRegion(const LibraryEntry& entry) const;

	QJsonObject overrides(const LibraryEntry& entry) const;
	void setOverrides(const LibraryEntry& entry, const QJsonObject& data);

	QImage customImage(const LibraryEntry& entry) const;
	QImage downloadedImage(const LibraryEntry& entry) const;
	void setCustomImage(const LibraryEntry& entry, const QImage& image);
	void clearCustomImage(const LibraryEntry& entry);

	Kind kind() const { return m_kind; }
	void setKind(Kind kind);

	bool autoDownload() const { return m_autoDownload; }
	void setAutoDownload(bool enabled);

	// Queue downloads. Games that already have art (or that were looked up
	// before without success) are skipped unless force is set.
	void download(const QList<LibraryEntry>& entries, bool force = false);
	void cancelDownloads();
	bool downloading() const { return !m_queue.isEmpty() || m_active; }

signals:
	void entryChanged(const QString& fullpath);
	void allChanged();
	void downloadProgress(int done, int total, int found);
	void downloadFinished(int found, int missing, int failed);

private:
	struct Job {
		QString fullpath;
		QString key;
		QStringList urls;
		QString target;
		Kind kind = Kind::BOXART;
		int next = 0;
	};

	QString key(const LibraryEntry& entry) const;
	QString kindDir() const;
	QString artPath(const QString& key) const;
	QString customPath(const QString& key) const;
	QPixmap placeholder(const LibraryEntry& entry) const;
	QStringList candidateUrls(const LibraryEntry& entry) const;
	void invalidate(const QString& key);
	void loadOverrides();
	void saveOverrides();
	void loadMissing();
	void saveMissing();
	void startNext();
	void requestFinished(QNetworkReply* reply);

	ConfigController* m_config;
	QString m_root;
	Kind m_kind = Kind::BOXART;
	bool m_autoDownload = true;

	QJsonObject m_overrides;
	QSet<QString> m_missing; // keys with no art for the current kind
	mutable QHash<QString, QPixmap> m_coverCache;
	mutable QHash<QString, QIcon> m_iconCache;
	mutable QHash<QString, QString> m_publisherCache;
	mutable QHash<QString, QPixmap> m_placeholderCache;

	QList<Job> m_queue;
	Job m_current;
	bool m_active = false;
	int m_total = 0;
	int m_done = 0;
	int m_found = 0;
	int m_missingCount = 0;
	int m_failedCount = 0;
};

}
