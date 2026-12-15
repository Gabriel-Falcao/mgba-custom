/* Copyright (c) 2026 mGBA contributors
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */
#include "library/LibraryArt.h"
#include "library/moc_LibraryArt.cpp"

#include "ConfigController.h"
#include "GBAApp.h"

#include <mgba/core/version.h>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLinearGradient>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPainter>
#include <QPainterPath>
#include <QRegularExpression>
#include <QUrl>

using namespace QGBA;

namespace {

const int MAX_ART_SIZE = 512;
const int COVER_SIZE = 256;

const char* const KIND_DIRS[] = { "boxart", "title", "snap" };
const char* const KIND_REMOTE[] = { "Named_Boxarts", "Named_Titles", "Named_Snaps" };

// Region words used by No-Intro names, e.g. "Game (USA, Europe)"
const QStringList REGION_WORDS{
	"USA", "Europe", "Japan", "World", "France", "Germany", "Spain", "Italy",
	"Netherlands", "Sweden", "Australia", "Korea", "China", "Brazil", "Canada",
	"Asia", "Scandinavia", "UK", "Taiwan", "Hong Kong", "Russia", "Denmark",
	"Norway", "Finland", "Portugal", "Greece", "Mexico", "Latin America", "Unknown",
};

bool isRegionGroup(const QString& group) {
	for (const QString& part : group.split(',')) {
		if (REGION_WORDS.contains(part.trimmed())) {
			return true;
		}
	}
	return false;
}

bool isLanguageGroup(const QString& group) {
	static const QRegularExpression lang("^[A-Z][a-z](-[A-Z][a-z])?(,[A-Z][a-z](-[A-Z][a-z])?)*$");
	return lang.match(group.trimmed()).hasMatch();
}

// "Pokemon - Emerald Version (USA, Europe)" -> region "USA, Europe"
QString regionFromName(const QString& name) {
	static const QRegularExpression groups("\\(([^()]*)\\)");
	auto it = groups.globalMatch(name);
	while (it.hasNext()) {
		QString g = it.next().captured(1);
		if (isRegionGroup(g)) {
			return g.trimmed();
		}
	}
	return QString();
}

// Removes the region and language groups from a No-Intro name, they are
// shown in their own column. Other tags such as "(Rev 1)" are kept.
QString cleanName(const QString& name) {
	static const QRegularExpression groups("\\s*\\(([^()]*)\\)");
	QString out = name;
	auto it = groups.globalMatch(name);
	QList<QPair<int, int>> cut;
	while (it.hasNext()) {
		auto m = it.next();
		QString g = m.captured(1);
		if (isRegionGroup(g) || isLanguageGroup(g)) {
			cut.prepend(qMakePair(m.capturedStart(0), m.capturedLength(0)));
		}
	}
	for (const auto& c : cut) {
		out.remove(c.first, c.second);
	}
	out = out.trimmed();
	return out.isEmpty() ? name : out;
}

QString regionFromGameCode(const QByteArray& code) {
	if (code.size() < 4) {
		return QString();
	}
	switch (code[3]) {
	case 'J': return "Japan";
	case 'E': return "USA";
	case 'P': return "Europe";
	case 'X': case 'Y': return "Europe";
	case 'D': return "Germany";
	case 'F': return "France";
	case 'S': return "Spain";
	case 'I': return "Italy";
	case 'H': return "Netherlands";
	case 'K': return "Korea";
	case 'C': return "China";
	case 'U': return "Australia";
	default: return QString();
	}
}

// Licensee (maker) codes found in GBA headers and in newer GB/GBC headers.
QString makerName(const QString& code) {
	static const QHash<QString, QString> makers{
		{"01", "Nintendo"}, {"08", "Capcom"}, {"0A", "Jaleco"}, {"13", "Electronic Arts"},
		{"18", "Hudson Soft"}, {"41", "Ubisoft"}, {"52", "Activision"}, {"5D", "Midway"},
		{"5G", "Majesco"}, {"64", "LucasArts"}, {"69", "Electronic Arts"}, {"70", "Infogrames"},
		{"78", "THQ"}, {"7D", "Vivendi Universal"}, {"8P", "Sega"}, {"9B", "Tecmo"},
		{"A4", "Konami"}, {"AF", "Namco"}, {"B2", "Bandai"}, {"B4", "Enix"},
		{"C8", "Koei"}, {"E9", "Natsume"}, {"EB", "Atlus"},
	};
	return makers.value(code.toUpper());
}

// Old (single byte) GB licensee codes, used when 0x14B != 0x33.
QString oldMakerName(quint8 code) {
	static const QHash<int, QString> makers{
		{0x01, "Nintendo"}, {0x08, "Capcom"}, {0x0A, "Jaleco"}, {0x13, "Electronic Arts"},
		{0x18, "Hudson Soft"}, {0x41, "Ubisoft"}, {0x52, "Activision"}, {0x69, "Electronic Arts"},
		{0x70, "Infogrames"}, {0x78, "THQ"}, {0x9B, "Tecmo"}, {0xA4, "Konami"},
		{0xAF, "Namco"}, {0xB2, "Bandai"}, {0xB4, "Enix"}, {0xC8, "Koei"}, {0xE9, "Natsume"},
		{0xEB, "Atlus"},
	};
	return makers.value(code);
}

QString libretroName(const QString& name) {
	QString out = name;
	for (QChar c : QStringLiteral("&*/:`<>?\\|\"")) {
		out.replace(c, '_');
	}
	return out;
}

QImage limitSize(const QImage& image) {
	if (image.width() > MAX_ART_SIZE || image.height() > MAX_ART_SIZE) {
		return image.scaled(MAX_ART_SIZE, MAX_ART_SIZE, Qt::KeepAspectRatio, Qt::SmoothTransformation);
	}
	return image;
}

// Pads an image to a square so every cover lines up in the grid.
QPixmap squarePixmap(const QImage& image, int size) {
	QImage scaled = image.scaled(size, size, Qt::KeepAspectRatio, Qt::SmoothTransformation);
	QPixmap out(size, size);
	out.fill(Qt::transparent);
	QPainter p(&out);
	p.setRenderHint(QPainter::SmoothPixmapTransform);
	p.drawImage((size - scaled.width()) / 2, (size - scaled.height()) / 2, scaled);
	return out;
}

}

LibraryArt::LibraryArt(ConfigController* config, QObject* parent)
	: QObject(parent)
	, m_config(config)
{
	m_root = ConfigController::configDir() + "/library-art";
	QDir().mkpath(m_root + "/custom");
	for (const char* dir : KIND_DIRS) {
		QDir().mkpath(m_root + "/" + dir);
	}

	if (m_config) {
		QVariant kind = m_config->getQtOption("artKind", "library");
		if (kind.isValid()) {
			int k = kind.toInt();
			if (k >= 0 && k <= 2) {
				m_kind = static_cast<Kind>(k);
			}
		}
		QVariant autoDl = m_config->getQtOption("artAutoDownload", "library");
		if (autoDl.isValid()) {
			m_autoDownload = autoDl.toBool();
		}
	}

	loadOverrides();
	loadMissing();
}

LibraryArt::~LibraryArt() {
	cancelDownloads();
}

QString LibraryArt::key(const LibraryEntry& entry) const {
	bool hasSha1 = false;
	for (char c : entry.sha1) {
		if (c) {
			hasSha1 = true;
			break;
		}
	}
	if (hasSha1) {
		return QString::fromLatin1(entry.sha1.toHex());
	}
	return QStringLiteral("%1-%2").arg(entry.crc32, 8, 16, QChar('0')).arg(qulonglong(entry.filesize));
}

QString LibraryArt::kindDir() const {
	return m_root + "/" + KIND_DIRS[static_cast<int>(m_kind)];
}

QString LibraryArt::artPath(const QString& k) const {
	return kindDir() + "/" + k + ".png";
}

QString LibraryArt::customPath(const QString& k) const {
	return m_root + "/custom/" + k + ".png";
}

// ---------------------------------------------------------------- metadata

QString LibraryArt::originalTitle(const LibraryEntry& entry) const {
	if (entry.title.isEmpty()) {
		return cleanName(QFileInfo(entry.filename).completeBaseName());
	}
	return cleanName(entry.title);
}

QString LibraryArt::originalRegion(const LibraryEntry& entry) const {
	QString region;
	if (!entry.title.isEmpty()) {
		region = regionFromName(entry.title);
	}
	if (region.isEmpty()) {
		region = regionFromName(entry.filename);
	}
	if (region.isEmpty() && entry.platform == mPLATFORM_GBA) {
		region = regionFromGameCode(entry.internalCode);
	}
	return region;
}

QString LibraryArt::originalPublisher(const LibraryEntry& entry) const {
	QString k = key(entry);
	auto cached = m_publisherCache.constFind(k);
	if (cached != m_publisherCache.constEnd()) {
		return *cached;
	}

	// Read the maker code straight from the header. Games inside archives
	// are skipped (it would mean decompressing them just for this).
	QString result;
	QFile file(entry.fullpath);
	if (file.open(QIODevice::ReadOnly)) {
		if (entry.platform == mPLATFORM_GBA) {
			if (file.seek(0xB0)) {
				QByteArray code = file.read(2);
				if (code.size() == 2) {
					result = makerName(QString::fromLatin1(code));
				}
			}
		} else if (entry.platform == mPLATFORM_GB) {
			if (file.seek(0x144)) {
				QByteArray hdr = file.read(8); // 0x144..0x14B
				if (hdr.size() == 8) {
					quint8 oldCode = quint8(hdr[7]);
					if (oldCode == 0x33) {
						result = makerName(QString::fromLatin1(hdr.left(2)));
					} else {
						result = oldMakerName(oldCode);
					}
				}
			}
		}
	}
	m_publisherCache.insert(k, result);
	return result;
}

QString LibraryArt::title(const LibraryEntry& entry, bool showFilename) const {
	QJsonObject o = m_overrides.value(key(entry)).toObject();
	if (o.contains("title")) {
		return o.value("title").toString();
	}
	if (showFilename) {
		return entry.filename;
	}
	return originalTitle(entry);
}

QString LibraryArt::publisher(const LibraryEntry& entry) const {
	QJsonObject o = m_overrides.value(key(entry)).toObject();
	if (o.contains("publisher")) {
		return o.value("publisher").toString();
	}
	return originalPublisher(entry);
}

QString LibraryArt::region(const LibraryEntry& entry) const {
	QJsonObject o = m_overrides.value(key(entry)).toObject();
	if (o.contains("region")) {
		return o.value("region").toString();
	}
	return originalRegion(entry);
}

bool LibraryArt::edited(const LibraryEntry& entry) const {
	QString k = key(entry);
	return m_overrides.contains(k) || QFile::exists(customPath(k));
}

QJsonObject LibraryArt::overrides(const LibraryEntry& entry) const {
	return m_overrides.value(key(entry)).toObject();
}

void LibraryArt::setOverrides(const LibraryEntry& entry, const QJsonObject& data) {
	QString k = key(entry);
	if (data.isEmpty()) {
		m_overrides.remove(k);
	} else {
		m_overrides.insert(k, data);
	}
	saveOverrides();
	emit entryChanged(entry.fullpath);
}

void LibraryArt::loadOverrides() {
	QFile f(m_root + "/overrides.json");
	if (f.open(QIODevice::ReadOnly)) {
		QJsonDocument doc = QJsonDocument::fromJson(f.readAll());
		if (doc.isObject()) {
			m_overrides = doc.object();
		}
	}
}

void LibraryArt::saveOverrides() {
	QFile f(m_root + "/overrides.json");
	if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
		f.write(QJsonDocument(m_overrides).toJson(QJsonDocument::Indented));
	}
}

// ---------------------------------------------------------------- images

QImage LibraryArt::customImage(const LibraryEntry& entry) const {
	return QImage(customPath(key(entry)));
}

QImage LibraryArt::downloadedImage(const LibraryEntry& entry) const {
	return QImage(artPath(key(entry)));
}

void LibraryArt::setCustomImage(const LibraryEntry& entry, const QImage& image) {
	QString k = key(entry);
	limitSize(image).save(customPath(k), "PNG");
	invalidate(k);
	emit entryChanged(entry.fullpath);
}

void LibraryArt::clearCustomImage(const LibraryEntry& entry) {
	QString k = key(entry);
	QFile::remove(customPath(k));
	invalidate(k);
	emit entryChanged(entry.fullpath);
}

void LibraryArt::invalidate(const QString& k) {
	m_coverCache.remove(k);
	m_iconCache.remove(k);
}

QPixmap LibraryArt::placeholder(const LibraryEntry& entry) const {
	QString platform = entry.displayPlatform();
	auto cached = m_placeholderCache.constFind(platform);
	if (cached != m_placeholderCache.constEnd()) {
		return *cached;
	}

	QColor top, bottom;
	if (platform == "GBA") {
		top = QColor(0x6a, 0x4c, 0xc8);
		bottom = QColor(0x3b, 0x2a, 0x7a);
	} else if (platform == "GBC") {
		top = QColor(0x2a, 0xa1, 0x98);
		bottom = QColor(0x17, 0x5e, 0x6a);
	} else if (platform == "SGB") {
		top = QColor(0xc0, 0x4b, 0x4b);
		bottom = QColor(0x6e, 0x24, 0x2b);
	} else {
		top = QColor(0x8a, 0x95, 0x7a);
		bottom = QColor(0x4b, 0x55, 0x44);
	}

	const int s = COVER_SIZE;
	QPixmap pm(s, s);
	pm.fill(Qt::transparent);
	QPainter p(&pm);
	p.setRenderHint(QPainter::Antialiasing);
	QLinearGradient grad(0, 0, 0, s);
	grad.setColorAt(0, top);
	grad.setColorAt(1, bottom);
	QPainterPath path;
	path.addRoundedRect(QRectF(8, 8, s - 16, s - 16), 18, 18);
	p.fillPath(path, grad);

	QIcon logo(QStringLiteral(":/res/%1-icon-256.png").arg(platform.toLower()));
	QPixmap logoPm = logo.pixmap(s / 2, s / 2);
	if (!logoPm.isNull()) {
		p.setOpacity(0.9);
		p.drawPixmap((s - logoPm.width()) / 2, (s - logoPm.height()) / 2 - 12, logoPm);
		p.setOpacity(1);
	}
	QFont f = p.font();
	f.setBold(true);
	f.setPixelSize(28);
	p.setFont(f);
	p.setPen(QColor(255, 255, 255, 220));
	p.drawText(QRect(0, s - 64, s, 40), Qt::AlignCenter, platform);
	p.end();

	m_placeholderCache.insert(platform, pm);
	return pm;
}

QPixmap LibraryArt::cover(const LibraryEntry& entry) const {
	QString k = key(entry);
	auto cached = m_coverCache.constFind(k);
	if (cached != m_coverCache.constEnd()) {
		return *cached;
	}

	QImage image(customPath(k));
	if (image.isNull()) {
		image = QImage(artPath(k));
	}
	QPixmap pm;
	if (image.isNull()) {
		pm = placeholder(entry);
	} else {
		pm = squarePixmap(image, COVER_SIZE);
	}
	m_coverCache.insert(k, pm);
	return pm;
}

QIcon LibraryArt::icon(const LibraryEntry& entry) const {
	QString k = key(entry);
	auto cached = m_iconCache.constFind(k);
	if (cached != m_iconCache.constEnd()) {
		return *cached;
	}
	QIcon ic(cover(entry));
	m_iconCache.insert(k, ic);
	return ic;
}

void LibraryArt::setKind(Kind kind) {
	if (kind == m_kind) {
		return;
	}
	cancelDownloads();
	m_kind = kind;
	if (m_config) {
		m_config->setQtOption("artKind", static_cast<int>(kind), "library");
	}
	m_coverCache.clear();
	m_iconCache.clear();
	loadMissing();
	emit allChanged();
}

void LibraryArt::setAutoDownload(bool enabled) {
	m_autoDownload = enabled;
	if (m_config) {
		m_config->setQtOption("artAutoDownload", enabled, "library");
	}
}

// ---------------------------------------------------------------- downloading

void LibraryArt::loadMissing() {
	m_missing.clear();
	QFile f(kindDir() + "/missing.json");
	if (f.open(QIODevice::ReadOnly)) {
		for (const QJsonValue& v : QJsonDocument::fromJson(f.readAll()).array()) {
			m_missing.insert(v.toString());
		}
	}
}

void LibraryArt::saveMissing() {
	QJsonArray arr;
	for (const QString& k : m_missing) {
		arr.append(k);
	}
	QFile f(kindDir() + "/missing.json");
	if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
		f.write(QJsonDocument(arr).toJson(QJsonDocument::Compact));
	}
}

QStringList LibraryArt::candidateUrls(const LibraryEntry& entry) const {
	QStringList systems;
	QString platform = entry.displayPlatform();
	if (platform == "GBA") {
		systems << "Nintendo - Game Boy Advance";
	} else if (platform == "GBC") {
		systems << "Nintendo - Game Boy Color" << "Nintendo - Game Boy";
	} else {
		systems << "Nintendo - Game Boy" << "Nintendo - Game Boy Color";
	}

	// The No-Intro name from mGBA's database is what libretro uses; the file
	// name is a good second guess since many people keep No-Intro names.
	QStringList names;
	if (!entry.title.isEmpty()) {
		names << entry.title;
	}
	QString base = QFileInfo(entry.filename).completeBaseName();
	if (!base.isEmpty() && !names.contains(base)) {
		names << base;
	}

	QStringList urls;
	const QString remote = KIND_REMOTE[static_cast<int>(m_kind)];
	for (const QString& system : systems) {
		for (const QString& name : names) {
			QString path = QStringLiteral("/%1/%2/%3.png").arg(system, remote, libretroName(name));
			QUrl url;
			url.setScheme("https");
			url.setHost("thumbnails.libretro.com");
			url.setPath(path);
			urls << url.toString(QUrl::FullyEncoded);
		}
	}
	return urls;
}

void LibraryArt::download(const QList<LibraryEntry>& entries, bool force) {
	QSet<QString> queued;
	for (const Job& j : m_queue) {
		queued.insert(j.key);
	}
	if (m_active) {
		queued.insert(m_current.key);
	}

	bool forgotMissing = false;
	for (const LibraryEntry& entry : entries) {
		QString k = key(entry);
		if (queued.contains(k)) {
			continue;
		}
		if (!force) {
			if (QFile::exists(artPath(k)) || m_missing.contains(k)) {
				continue;
			}
		} else if (m_missing.remove(k)) {
			forgotMissing = true;
		}
		Job job;
		job.fullpath = entry.fullpath;
		job.key = k;
		job.urls = candidateUrls(entry);
		job.target = artPath(k);
		job.kind = m_kind;
		if (job.urls.isEmpty()) {
			continue;
		}
		m_queue.append(job);
		queued.insert(k);
		++m_total;
	}
	if (forgotMissing) {
		saveMissing();
	}
	if (!m_active) {
		startNext();
	}
}

void LibraryArt::cancelDownloads() {
	m_queue.clear();
	m_total = m_done = m_found = m_missingCount = m_failedCount = 0;
}

void LibraryArt::startNext() {
	if (m_queue.isEmpty()) {
		if (m_active || m_total) {
			m_active = false;
			emit downloadFinished(m_found, m_missingCount, m_failedCount);
		}
		m_active = false;
		m_total = m_done = m_found = m_missingCount = m_failedCount = 0;
		return;
	}
	m_active = true;
	m_current = m_queue.takeFirst();

	QNetworkRequest req{QUrl(m_current.urls[m_current.next])};
	req.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("%1/%2 (+https://mgba.io)").arg(projectName).arg(projectVersion));
	req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
	req.setTransferTimeout(20000);
	QNetworkReply* reply = GBAApp::app()->netman()->get(req);
	connect(reply, &QNetworkReply::finished, this, [this, reply]() {
		requestFinished(reply);
	});
}

void LibraryArt::requestFinished(QNetworkReply* reply) {
	reply->deleteLater();
	int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();

	if (!m_active) {
		return;
	}
	if (m_current.kind != m_kind) {
		// art type changed while this was downloading: drop the result
		startNext();
		return;
	}

	QImage image;
	if (reply->error() == QNetworkReply::NoError && status == 200) {
		image.loadFromData(reply->readAll());
	}

	if (!image.isNull()) {
		limitSize(image).save(m_current.target, "PNG");
		invalidate(m_current.key);
		++m_found;
		emit entryChanged(m_current.fullpath);
	} else if (reply->error() == QNetworkReply::ContentNotFoundError || status == 404 || status == 200) {
		// Not found under this name: try the next candidate
		++m_current.next;
		if (m_current.next < m_current.urls.size()) {
			m_active = false;
			m_queue.prepend(m_current);
			startNext();
			return;
		}
		m_missing.insert(m_current.key);
		saveMissing();
		++m_missingCount;
	} else {
		// Network trouble (offline, timeout...): don't remember as missing
		++m_failedCount;
	}

	++m_done;
	emit downloadProgress(m_done, m_total, m_found);
	startNext();
}
