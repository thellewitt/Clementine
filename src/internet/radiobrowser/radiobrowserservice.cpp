/* This file is part of Clementine.
   Copyright 2021, Fabio Bas <ctrlaltca@gmail.com>
   Copyright 2026, Triala Boomdeay <bradfordspencer03@gmail.com>

   Clementine is free software: you can redistribute it and/or modify
   it under the terms of the GNU General Public License as published by
   the Free Software Foundation, either version 3 of the License, or
   (at your option) any later version.

   Clementine is distributed in the hope that it will be useful,
   but WITHOUT ANY WARRANTY; without even the implied warranty of
   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
   GNU General Public License for more details.

   You should have received a copy of the GNU General Public License
   along with Clementine.  If not, see <http://www.gnu.org/licenses/>.
*/

#include "radiobrowserservice.h"

#include <QCoreApplication>
#include <QDesktopServices>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMenu>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QDnsLookup>
#include <QHostInfo>
#include <QRandomGenerator>
#include <algorithm>
#include <random>
#include <QtDebug>

#include "core/application.h"
#include "core/logging.h"
#include "core/network.h"
#include "core/player.h"
#include "core/taskmanager.h"
#include "core/utilities.h"
#include "globalsearch/globalsearch.h"
#include "globalsearch/radiobrowsersearchprovider.h"
#include "internet/internetradio/savedradio.h"
#include "radiobrowserurlhandler.h"
#include "ui/iconloader.h"

Q_DECLARE_METATYPE(QStandardItem*)

namespace {
struct Branch {
  QString name;
  QString list_url;
  QString items_url;
  RadioBrowserService::Type type;
};

QList<Branch> BranchList = {
    {"By Country", "%1/json/countries",
     "%1/json/stations/bycountryexact/%2?hidebroken=true",
     RadioBrowserService::Type_Category},
    {"By Language", "%1/json/languages",
     "%1/json/stations/bylanguageexact/%2?hidebroken=true",
     RadioBrowserService::Type_Category},
    {"By Tag", "%1/json/tags", "%1/json/stations/bytagexact/%2?hidebroken=true",
     RadioBrowserService::Type_Category},
    {"By Codec", "%1/json/codecs",
     "%1/json/stations/bycodecexact/%2?hidebroken=true",
     RadioBrowserService::Type_Category},
    {"Top 100 Clicked", "",
     "%1/json/stations/search?order=clickcount&reverse=true&limit=100",
     RadioBrowserService::Type_Top100},
    {"Top 100 Voted", "",
     "%1/json/stations/search?order=votes&reverse=true&limit=100",
     RadioBrowserService::Type_Top100},
    {"Top 100 Trending", "",
     "%1/json/stations/search?order=clicktrend&reverse=true&limit=100",
     RadioBrowserService::Type_Top100}};

QString SearchUrl = "%1/json/stations/byname/%2?limit=%3";
QString StationDetailsUrl = "%1/json/stations/byuuid?uuids=%2";
QString PlayClickUrl = "%1/json/url/%2";

void ReadStation(const QJsonObject& item, RadioBrowserService::StreamList* ret,
                 RadioBrowserUrlHandler* url_handler_) {
  RadioBrowserService::Stream stream;
  stream.name_ = item["name"].toString();
  QUrl url(item["stationuuid"].toString());
  url.setScheme(url_handler_->scheme());
  stream.url_ = url;
  QUrl favicon(item["favicon"].toString());
  stream.favicon_ = favicon;
  ret->append(stream);
}

void PopulateCategory(QStandardItem* parentItem, QStringList& elements) {
  if (parentItem->hasChildren())
    parentItem->removeRows(0, parentItem->rowCount());

  for (auto element : elements) {
    QStandardItem* item = new QStandardItem(
        IconLoader::Load("icon_radio", IconLoader::Lastfm), QString());
    item->setText(element);
    item->setData(RadioBrowserService::Type_CategoryItem,
                  InternetModel::Role_Type);
    item->setData(true, InternetModel::Role_CanLazyLoad);
    parentItem->appendRow(item);
  }
}

void PopulateStreams(QStandardItem* parentItem,
                     RadioBrowserService::StreamList& streams) {
  if (parentItem->hasChildren())
    parentItem->removeRows(0, parentItem->rowCount());

  for (auto stream : streams) {
    QStandardItem* item = new QStandardItem(
        IconLoader::Load("icon_radio", IconLoader::Lastfm), QString());
    item->setText(stream.name_);
    item->setData(
        QVariant::fromValue(stream.ToSong(RadioBrowserService::kServiceName)),
        InternetModel::Role_SongMetadata);
    item->setData(InternetModel::PlayBehaviour_SingleItem,
                  InternetModel::Role_PlayBehaviour);
    item->setData(InternetModel::Type_Track, InternetModel::Role_Type);

    parentItem->appendRow(item);
  }
}
}  // namespace

bool operator<(const RadioBrowserService::Stream& a,
               const RadioBrowserService::Stream& b) {
  return a.name_.compare(b.name_, Qt::CaseInsensitive) < 0;
}

const char* RadioBrowserService::kServiceName = "Radio-Browser.info";
const char* RadioBrowserService::kSettingsGroup = "RadioBrowser";
const char* RadioBrowserService::kSchemeName = "radiobrowser";
const char* RadioBrowserService::defaultServer =
    "https://all.api.radio-browser.info";

RadioBrowserService::RadioBrowserService(Application* app,
                                         InternetModel* parent)
    : InternetService(kServiceName, app, parent, parent),
      root_(nullptr),
      station_menu_(nullptr),
      add_to_saved_radio_action_(nullptr),
      network_(new NetworkAccessManager(10000, this)),
      url_handler_(new RadioBrowserUrlHandler(app, this, this)),
      homepage_url_(QUrl("https://www.radio-browser.info")),
      icon_(IconLoader::Load("radiobrowser", IconLoader::Provider)) {
  app_->player()->RegisterUrlHandler(url_handler_);
  app_->global_search()->AddProvider(
      new RadioBrowserSearchProvider(app_, this, this));
  connect(app_->player(), SIGNAL(SongChangeRequestProcessed(QUrl, bool)), this,
          SLOT(SongChangeRequestProcessed(QUrl, bool)));
}

QStandardItem* RadioBrowserService::CreateRootItem() {
  root_ = new QStandardItem(icon_, RadioBrowserService::kServiceName);
  root_->setData(true, InternetModel::Role_CanLazyLoad);
  return root_;
}

void RadioBrowserService::LazyPopulate(QStandardItem* item) {
  switch (item->data(InternetModel::Role_Type).toInt()) {
    case InternetModel::Type_Service:
      RefreshRootItem();
      break;
    case RadioBrowserService::Type_Category:
      RefreshCategory(item);
      break;
    case RadioBrowserService::Type_CategoryItem:
      RefreshCategoryItem(item);
      break;
    case RadioBrowserService::Type_Top100:
      RefreshTop100(item);
      break;
    default:
      break;
  }
}

void RadioBrowserService::RefreshRootItem() {
  if (!EnsureServerConfig()) {
    ShowConfig();
    return;
  }

  if (root_->hasChildren()) root_->removeRows(0, root_->rowCount());
  for (auto branch : BranchList) {
    QStandardItem* item = new QStandardItem(
        IconLoader::Load("icon_radio", IconLoader::Lastfm), QString());
    item->setText(branch.name);
    item->setData(branch.type, InternetModel::Role_Type);
    item->setData(branch.list_url, RadioBrowserService::Role_ListUrl);
    item->setData(branch.items_url, RadioBrowserService::Role_ItemsUrl);
    item->setData(true, InternetModel::Role_CanLazyLoad);
    root_->appendRow(item);
  }
}

void RadioBrowserService::RefreshCategory(QStandardItem* item) {
  if (!EnsureServerConfig()) {
    ShowConfig();
    return;
  }

  QString determined_url = item->data(RadioBrowserService::Role_ListUrl)
                               .toString()
                               .arg(main_server_url_);
  QUrl url(determined_url);

  int task_id = app_->task_manager()->StartTask(tr("Getting channels"));

  Get(url, [=](QNetworkReply* reply) {
    app_->task_manager()->SetTaskFinished(task_id);
    reply->deleteLater();

    QJsonDocument document = ParseJsonReply(reply);
    if (document.isNull()) {
      LastRequestFailed();
      return;
    }

    QStringList list;
    QJsonArray contents = document.array();
    qLog(Debug) << "RadioBrowser station list found:" << contents.size();

    for (const QJsonValue& c : contents) {
      QJsonObject item = c.toObject();
      list << item["name"].toString();
    }

    PopulateCategory(item, list);
  });
}

void RadioBrowserService::RefreshCategoryItem(QStandardItem* item) {
  if (!EnsureServerConfig()) {
    ShowConfig();
    return;
  }

  QStandardItem* parent = item->parent();
  const QString encoded_tag =
      QString::fromLatin1(QUrl::toPercentEncoding(item->text()));

  QString determined_url = parent->data(RadioBrowserService::Role_ItemsUrl)
                                .toString()
                                .arg(main_server_url_, encoded_tag);
  QUrl url(determined_url);

  int task_id = app_->task_manager()->StartTask(tr("Getting channels"));

  Get(url, [=](QNetworkReply* reply) {
    this->RefreshStreamsFinished(reply, task_id, item);
  });
}

void RadioBrowserService::RefreshTop100(QStandardItem* item) {
  if (!EnsureServerConfig()) {
    ShowConfig();
    return;
  }

  QString determined_url = item->data(RadioBrowserService::Role_ItemsUrl)
                               .toString()
                               .arg(main_server_url_);
  QUrl url(determined_url);

  int task_id = app_->task_manager()->StartTask(tr("Getting channels"));

  Get(url, [=](QNetworkReply* reply) {
    this->RefreshStreamsFinished(reply, task_id, item);
  });
}

void RadioBrowserService::ShowContextMenu(const QPoint& global_pos) {
  if (!model()->current_index().isValid()) return;
  QStandardItem* item = model()->itemFromIndex(model()->current_index());
  if (!item) return;

  switch (item->data(InternetModel::Role_Type).toInt()) {
    case InternetModel::Type_Service:
      GetContextMenu(item)->popup(global_pos);
      break;
    case InternetModel::Type_Track:
      GetStationMenu(item)->popup(global_pos);
      break;
    default:
      break;
  }
}

QMenu* RadioBrowserService::GetContextMenu(QStandardItem* item) {
  Q_UNUSED(item);
  if (!context_menu_) {
    context_menu_.reset(new QMenu);
    context_menu_->addAction(IconLoader::Load("download", IconLoader::Base),
                             tr("Open %1 in browser").arg(homepage_url_.host()),
                             this, SLOT(Homepage()));

    context_menu_->addAction(IconLoader::Load("view-refresh", IconLoader::Base),
                             tr("Refresh channels"), this,
                             SLOT(ReloadSettings()));
    context_menu_->addAction(IconLoader::Load("configure", IconLoader::Base),
                             tr("Configure..."), this, SLOT(ShowConfig()));
  }
  return context_menu_.get();
}

QMenu* RadioBrowserService::GetStationMenu(QStandardItem* item) {
  if (!station_menu_) {
    station_menu_.reset(new QMenu);
    station_menu_->addActions(GetPlaylistActions());
    add_to_saved_radio_action_.reset(
        new QAction(IconLoader::Load("document-open-remote", IconLoader::Base),
                    tr("Add to your radio streams"), station_menu_.get()));
    connect(add_to_saved_radio_action_.get(), &QAction::triggered, this,
            &RadioBrowserService::AddToSavedRadio);
    station_menu_->addAction(add_to_saved_radio_action_.get());
  }
  add_to_saved_radio_action_->setData(QVariant::fromValue(item));
  return station_menu_.get();
}

void RadioBrowserService::RefreshStreamsFinished(QNetworkReply* reply,
                                                 int task_id,
                                                 QStandardItem* item) {
  app_->task_manager()->SetTaskFinished(task_id);
  reply->deleteLater();
  QJsonDocument document = ParseJsonReply(reply);
  if (document.isNull()) {
    LastRequestFailed();
    return;
  }

  StreamList list;
  QJsonArray contents = document.array();
  qLog(Debug) << "RadioBrowser station list found:" << contents.size();
  for (const QJsonValue& c : contents) {
    QJsonObject station = c.toObject();
    ReadStation(station, &list, url_handler_);
  }

  PopulateStreams(item, list);
}

Song RadioBrowserService::Stream::ToSong(const QString& prefix) const {
  QString song_title = name_.trimmed();
  if (!song_title.startsWith(prefix)) {
    song_title = prefix + " " + song_title;
  }

  Song ret;
  ret.set_valid(true);
  ret.set_title(song_title);
  ret.set_artist(name_);
  ret.set_url(url_);
  ret.set_art_automatic(favicon_.toString());
  return ret;
}

void RadioBrowserService::Homepage() {
  QDesktopServices::openUrl(homepage_url_);
}

PlaylistItem::Options RadioBrowserService::playlistitem_options() const {
  return PlaylistItem::PauseDisabled | PlaylistItem::SeekDisabled;
}

void RadioBrowserService::ReloadSettings() {
  QSettings s;
  s.beginGroup(kSettingsGroup);

  main_server_url_ =
      s.value("server", QVariant(RadioBrowserService::defaultServer))
          .toString();

  if (root_ && root_->hasChildren()) {
    root_->removeRows(0, root_->rowCount());
    root_->setData(true, InternetModel::Role_CanLazyLoad);
  }
}

bool RadioBrowserService::EnsureServerConfig() {
  return !main_server_url_.isEmpty();
}

void RadioBrowserService::DiscoverServers() {
  if (server_discovery_started_) return;

  server_discovery_started_ = true;
  pending_dns_lookups_ = 2;

  const QDnsLookup::Type record_types[] = {
      QDnsLookup::A, QDnsLookup::AAAA};

  for (const QDnsLookup::Type type : record_types) {
    QDnsLookup* lookup = new QDnsLookup(
        type, QStringLiteral("all.api.radio-browser.info"), this);

    connect(lookup, &QDnsLookup::finished, this, [this, lookup] {
      if (lookup->error() != QDnsLookup::NoError) {
        qLog(Debug) << "RadioBrowser DNS lookup failed:"
                    << lookup->errorString();
      } else {
        for (const QDnsHostAddressRecord& record :
             lookup->hostAddressRecords()) {
          const QString ip = record.value().toString();

          if (discovered_server_addresses_.contains(ip)) continue;

          discovered_server_addresses_.append(ip);
          ++pending_reverse_lookups_;

          QHostInfo::lookupHost(
              ip, this, [this, ip](const QHostInfo& reverse_info) {
                if (reverse_info.error() == QHostInfo::NoError) {
                  QString hostname = reverse_info.hostName().trimmed();

                  while (hostname.endsWith('.')) hostname.chop(1);

                  hostname = hostname.toLower();

                  if (hostname.endsWith(
                          QStringLiteral(".api.radio-browser.info")) &&
                      hostname !=
                          QStringLiteral("all.api.radio-browser.info")) {
                    const QString server_url =
                        QStringLiteral("https://%1").arg(hostname);

                    if (!discovered_server_urls_.contains(server_url)) {
                      discovered_server_urls_.append(server_url);

                      qLog(Debug) << "RadioBrowser discovered server:"
                                  << server_url;
                    }
                  }
                } else {
                  qLog(Debug) << "RadioBrowser reverse DNS failed:"
                              << ip << reverse_info.errorString();
                }

                --pending_reverse_lookups_;
                MaybeFinishServerDiscovery();
              });
        }
      }

      lookup->deleteLater();
      --pending_dns_lookups_;
      MaybeFinishServerDiscovery();
    });

    lookup->lookup();
  }
}

void RadioBrowserService::MaybeFinishServerDiscovery() {
  if (!server_discovery_started_ || server_discovery_finished_ ||
      pending_dns_lookups_ > 0 || pending_reverse_lookups_ > 0) {
    return;
  }

  server_discovery_finished_ = true;
  server_urls_ = discovered_server_urls_;

  std::mt19937 generator(QRandomGenerator::global()->generate());
  std::shuffle(server_urls_.begin(), server_urls_.end(), generator);

  // Use the shared endpoint over HTTP only as a last resort.
  // Its shared DNS address does not support HTTPS.
  QUrl fallback_url(main_server_url_);
  fallback_url.setScheme(QStringLiteral("http"));
  fallback_url.setPort(-1);

  const QString fallback_server_url = fallback_url.toString();

  if (!server_urls_.contains(fallback_server_url)) {
    server_urls_.append(fallback_server_url);
  }

  // Prefer the last server that responded successfully.
  if (!preferred_server_url_.isEmpty() &&
      server_urls_.removeOne(preferred_server_url_)) {
    server_urls_.prepend(preferred_server_url_);
  }

  qLog(Debug) << "RadioBrowser server discovery finished:"
              << server_urls_;

  StartPendingRequests();
}

void RadioBrowserService::StartPendingRequests() {
  const QList<PendingRequest> requests = pending_requests_;
  pending_requests_.clear();

  for (const PendingRequest& request : requests) {
    QStringList servers = server_urls_;

    if (!preferred_server_url_.isEmpty() &&
        servers.removeOne(preferred_server_url_)) {
      servers.prepend(preferred_server_url_);
    }

    GetFromServer(request.url, servers, 0, request.callback);
  }
}

void RadioBrowserService::Get(const QUrl& url, ReplyCallback callback) {
  const QUrl configured_server(main_server_url_);
  const bool use_discovery =
      configured_server.host().compare(
          QStringLiteral("all.api.radio-browser.info"),
          Qt::CaseInsensitive) == 0;

  // Respect explicitly configured servers.
  if (!use_discovery) {
    QNetworkReply* reply = network_->get(QNetworkRequest(url));

    connect(reply, &QNetworkReply::finished, this,
            [reply, callback] {
              if (callback) callback(reply);
            });
    return;
  }

  // Queue requests until server discovery completes.
  if (!server_discovery_finished_) {
    pending_requests_.append({url, callback});

    if (!server_discovery_started_) {
      DiscoverServers();
    }
    return;
  }

  QStringList servers = server_urls_;

  if (!preferred_server_url_.isEmpty() &&
      servers.removeOne(preferred_server_url_)) {
    servers.prepend(preferred_server_url_);
  }

  GetFromServer(url, servers, 0, callback);
}

void RadioBrowserService::GetFromServer(
    const QUrl& url, const QStringList& servers, int server_index,
    ReplyCallback callback) {

  // Fall back to the shared endpoint if no mirror is available.
  if (server_index >= servers.size()) {
    QUrl fallback_url(url);

    if (fallback_url.host().compare(
            QStringLiteral("all.api.radio-browser.info"),
            Qt::CaseInsensitive) == 0) {
      fallback_url.setScheme(QStringLiteral("http"));
      fallback_url.setPort(-1);
    }

    qLog(Warning) << "RadioBrowser falling back to shared endpoint:"
                  << fallback_url;

    QNetworkReply* reply =
        network_->get(QNetworkRequest(fallback_url));

    connect(reply, &QNetworkReply::finished, this,
            [reply, callback] {
              if (callback) callback(reply);
            });
    return;
  }

  const QString server = servers.at(server_index);
  const QUrl server_url(server);

  QUrl request_url(url);
  request_url.setScheme(server_url.scheme());
  request_url.setHost(server_url.host());
  request_url.setPort(server_url.port());

  qLog(Debug) << "RadioBrowser requesting:" << request_url;

  QNetworkReply* reply =
      network_->get(QNetworkRequest(request_url));

  connect(reply, &QNetworkReply::finished, this,
          [this, reply, url, servers, server_index, callback] {
    const int status =
        reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();

    const bool retryable =
        (status == 0 && reply->error() != QNetworkReply::NoError) ||
        status == 408 || status == 429 ||
        (status >= 500 && status <= 599);

    if (retryable) {
      // Don't keep preferring a mirror that just failed.
      if (servers.at(server_index) == preferred_server_url_) {
        preferred_server_url_.clear();
      }

      if (server_index + 1 < servers.size()) {
        qLog(Warning) << "RadioBrowser request failed on"
                      << servers.at(server_index)
                      << "HTTP status:" << status
                      << reply->errorString()
                      << "- trying another server";

        reply->deleteLater();

        GetFromServer(url, servers, server_index + 1, callback);
        return;
      }

      qLog(Warning) << "RadioBrowser exhausted available servers."
                    << "Last server:" << servers.at(server_index)
                    << "HTTP status:" << status
                    << reply->errorString();
    }

    // Remember successful HTTPS mirrors only.
    if (reply->error() == QNetworkReply::NoError &&
        QUrl(servers.at(server_index)).scheme() ==
            QStringLiteral("https")) {
      preferred_server_url_ = servers.at(server_index);

      qLog(Debug) << "RadioBrowser preferred server:"
                  << preferred_server_url_;
    }

    if (callback) callback(reply);
  });
}

void RadioBrowserService::LastRequestFailed() { ShowConfig(); }

void RadioBrowserService::ShowConfig() {
  app_->OpenSettingsDialogAtPage(SettingsDialog::Page_RadioBrowser);
}

void RadioBrowserService::Search(int search_id, const QString& query,
                                 const int limit) {
  QString determined_url = SearchUrl.arg(main_server_url_, query).arg(limit);
  QUrl url(determined_url);

  int task_id = app_->task_manager()->StartTask(tr("Getting channels"));

  Get(url, [=](QNetworkReply* reply) {
    app_->task_manager()->SetTaskFinished(task_id);
    reply->deleteLater();

    QJsonDocument document = ParseJsonReply(reply);

    StreamList list;
    QJsonArray contents = document.array();

    qLog(Debug) << "RadioBrowser station list found:" << contents.size();

    for (const QJsonValue& c : contents) {
      QJsonObject item = c.toObject();
      ReadStation(item, &list, url_handler_);
    }

    emit SearchFinished(search_id, list);
  });
}

void RadioBrowserService::ResolveStationUrl(
    const QUrl& original_url,
    std::function<void(const QUrl&)> callback) {
  qLog(Debug) << "RadioBrowser resolving station:" << original_url;

  QString determined_url =
      StationDetailsUrl.arg(main_server_url_, original_url.path());
  QUrl url(determined_url);

  int task_id = app_->task_manager()->StartTask(tr("Getting station"));

  Get(url, [=, this](QNetworkReply* reply) {
    app_->task_manager()->SetTaskFinished(task_id);
    reply->deleteLater();

    QJsonDocument document = ParseJsonReply(reply);
    QJsonArray contents = document.array();

    if (contents.isEmpty()) {
      if (callback) {
        callback(QUrl());
      } else {
        emit StationUrlResolveFailed(original_url);
      }
      return;
    }

    QJsonObject item = contents.first().toObject();

    QUrl stream_url(item["url_resolved"].toString());
    if (stream_url.isEmpty()) {
      stream_url.setUrl(item["url"].toString());
    }

    if (stream_url.isEmpty()) {
      if (callback) {
        callback(QUrl());
      } else {
        emit StationUrlResolveFailed(original_url);
      }
      return;
    }

    const QString host = stream_url.host().toLower();

    qLog(Debug) << "RadioBrowser resolved stream endpoint:"
                << stream_url
                << "scheme:" << stream_url.scheme()
                << "host:" << host
                << "port:" << stream_url.port()
                << "path:" << stream_url.path();

    // Prefer the working HTTPS listener for HearMe.fm AutoDJ.
    if (host == QStringLiteral("radio.hearme.fm") &&
        stream_url.scheme() == QStringLiteral("http") &&
        stream_url.path() == QStringLiteral("/autodj")) {
      const QUrl original_stream_url = stream_url;

      stream_url.setScheme(QStringLiteral("https"));
      stream_url.setPort(8270);
      stream_url.setPath(QStringLiteral("/stream"));

      qLog(Debug) << "RadioBrowser HearMe.fm endpoint corrected:"
                  << original_stream_url << "->" << stream_url;
    } else if (stream_url.scheme() == QStringLiteral("http") &&
               (host == QStringLiteral("stream.laut.fm") ||
                host.endsWith(QStringLiteral(".stream.laut.fm")))) {
      // Prefer HTTPS for laut.fm streams.
      stream_url.setScheme(QStringLiteral("https"));
    }

    Song ret;
    ret.set_valid(true);
    ret.set_title(item["name"].toString());
    ret.set_url(stream_url);
    ret.set_art_automatic(item["favicon"].toString());

    if (callback) {
      callback(stream_url);
    } else {
      emit StreamMetadataFound(original_url, ret);
    }
  });
}

void RadioBrowserService::SongChangeRequestProcessed(const QUrl& url,
                                                     bool valid) {
  if (!valid || url.scheme() != url_handler_->scheme()) return;

  // inform the server that the station is playing
  QString determined_url = PlayClickUrl.arg(main_server_url_, url.path());
  QUrl playUrl(determined_url);

  Get(playUrl, [](QNetworkReply* reply) {
    reply->deleteLater();
  });
}

void RadioBrowserService::AddToSavedRadio(bool checked) {
  Q_UNUSED(checked);
  QAction* action = qobject_cast<QAction*>(sender());
  if (!action) return;

  QStandardItem* item = action->data().value<QStandardItem*>();
  if (!item) return;

  Song station = item->data(InternetModel::Role_SongMetadata).value<Song>();
  InternetModel::Service<SavedRadio>()->Add(station.url(), station.artist(),
                                            QUrl(station.art_automatic()));
}
