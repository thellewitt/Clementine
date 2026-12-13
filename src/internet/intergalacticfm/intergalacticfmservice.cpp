/* This file is part of Clementine.
   Copyright 2010-2013, David Sansome <me@davidsansome.com>
   Copyright 2011, Tyler Rhodes <tyler.s.rhodes@gmail.com>
   Copyright 2011, Paweł Bara <keirangtp@gmail.com>
   Copyright 2012, 2014, John Maguire <john.maguire@gmail.com>
   Copyright 2014, Krzysztof Sobiecki <sobkas@gmail.com>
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

#include "intergalacticfmservice.h"

#include <QDataStream>
#include <QDesktopServices>
#include <QMenu>
#include <QUrl>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPersistentModelIndex>
#include <QRegularExpression>

#include "core/application.h"
#include "core/network.h"
#include "core/player.h"
#include "core/taskmanager.h"
#include "globalsearch/globalsearch.h"
#include "globalsearch/intergalacticfmsearchprovider.h"
#include "intergalacticfmurlhandler.h"
#include "internet/core/internetmodel.h"
#include "ui/iconloader.h"

const int IntergalacticFMServiceBase::kStreamsCacheDurationSecs =
    60 * 60 * 24 * 28;  // 4 weeks

namespace {

QUrl ExtractOgImage(const QByteArray& html, const QUrl& page_url) {
  const QString html_text = QString::fromUtf8(html);

  static const QRegularExpression meta_re(
      QStringLiteral(R"(<meta\b[^>]*>)"),
      QRegularExpression::CaseInsensitiveOption);

  static const QRegularExpression property_re(
      QStringLiteral(R"(\b(?:property|name)\s*=\s*(['"])\s*og:image\s*\1)"),
      QRegularExpression::CaseInsensitiveOption);

  static const QRegularExpression content_re(
      QStringLiteral(R"(\bcontent\s*=\s*(['"])(.*?)\1)"),
      QRegularExpression::CaseInsensitiveOption);

  auto matches = meta_re.globalMatch(html_text);

  while (matches.hasNext()) {
    const QString tag = matches.next().captured(0);

    if (!property_re.match(tag).hasMatch()) continue;

    const QRegularExpressionMatch content_match =
        content_re.match(tag);

    if (!content_match.hasMatch()) continue;

    QString image = content_match.captured(2).trimmed();
    image.replace(QStringLiteral("&amp;"), QStringLiteral("&"));

    if (image.isEmpty()) continue;

    QUrl image_url = page_url.resolved(
        QUrl(image, QUrl::TolerantMode));

    if (!image_url.isValid() || image_url.host().isEmpty())
      continue;

    if (image_url.scheme().compare(
            QStringLiteral("http"),
            Qt::CaseInsensitive) == 0) {
      image_url.setScheme(QStringLiteral("https"));
    }

    if (image_url.scheme().compare(
            QStringLiteral("https"),
            Qt::CaseInsensitive) != 0) {
      continue;
    }

    return image_url;
  }

  return QUrl();
}

}  // namespace

bool operator<(const IntergalacticFMServiceBase::Stream& a,
               const IntergalacticFMServiceBase::Stream& b) {
  return a.title_.compare(b.title_, Qt::CaseInsensitive) < 0;
}

IntergalacticFMServiceBase::IntergalacticFMServiceBase(
    Application* app, InternetModel* parent, const QString& name,
    const QUrl& homepage_url, const QUrl& donate_page_url, const QIcon& icon)
    : InternetService(name, app, parent, parent),
      url_scheme_(name.toLower().remove(' ')),
      url_handler_(new IntergalacticFMUrlHandler(app, this, this)),
      root_(nullptr),
      network_(new NetworkAccessManager(this)),
      streams_(name, "streams_v2", kStreamsCacheDurationSecs),
      name_(name),
      homepage_url_(homepage_url),
      donate_page_url_(donate_page_url),
      icon_(icon) {
  ReloadSettings();
  ForceRefreshStreams();

  app_->player()->RegisterUrlHandler(url_handler_);
  app_->global_search()->AddProvider(
      new IntergalacticFMSearchProvider(this, app_, this));
}

IntergalacticFMServiceBase::~IntergalacticFMServiceBase() {}

QStandardItem* IntergalacticFMServiceBase::CreateRootItem() {
  root_ = new QStandardItem(icon_, name_);
  root_->setData(true, InternetModel::Role_CanLazyLoad);
  return root_;
}

void IntergalacticFMServiceBase::LazyPopulate(QStandardItem* item) {
  switch (item->data(InternetModel::Role_Type).toInt()) {
    case InternetModel::Type_Service:
      RefreshStreams();
      break;

    case Type_VaultDirectory:
      FetchVaultDirectory(item);
      break;

    default:
      break;
  }
}

void IntergalacticFMServiceBase::FetchVaultDirectory(QStandardItem* item) {
  const QUrl directory_url = item->data(Role_DirectoryUrl).toUrl();

  if (!directory_url.isValid()) {
    item->setData(true, InternetModel::Role_CanLazyLoad);
    return;
  }

  const QPersistentModelIndex item_index(item->index());

  QNetworkRequest request(directory_url);
  request.setTransferTimeout(30000);

  QNetworkReply* reply = network_->get(request);
  const int task_id =
      app_->task_manager()->StartTask(tr("Loading Intergalactic FM vault"));

  connect(reply, &QNetworkReply::finished, this,
          [this, reply, task_id, item_index, directory_url]() {
            app_->task_manager()->SetTaskFinished(task_id);

            const QNetworkReply::NetworkError error = reply->error();
            const QString error_string = reply->errorString();
            const QByteArray html = reply->readAll();

            reply->deleteLater();

            if (!item_index.isValid()) return;

            QStandardItem* directory = model()->itemFromIndex(item_index);
            if (!directory) return;

            if (error != QNetworkReply::NoError) {
              directory->setData(true, InternetModel::Role_CanLazyLoad);
              app_->AddError(
                  tr("Failed to load Intergalactic FM vault directory:\n%1")
                      .arg(error_string));
              return;
            }

            const QRegularExpression anchor_re(
                QStringLiteral(R"(<a\b([^>]*)>(.*?)</a\s*>)"),
                QRegularExpression::CaseInsensitiveOption |
                    QRegularExpression::DotMatchesEverythingOption);

            const QRegularExpression href_re(
                QStringLiteral(R"(\bhref\s*=\s*(['"])(.*?)\1)"),
                QRegularExpression::CaseInsensitiveOption);

            const QRegularExpression class_re(
                QStringLiteral(R"(\bclass\s*=\s*(['"])(.*?)\1)"),
                QRegularExpression::CaseInsensitiveOption);

            const QString html_text = QString::fromUtf8(html);
            auto anchors = anchor_re.globalMatch(html_text);

            while (anchors.hasNext()) {
              const QRegularExpressionMatch anchor = anchors.next();
              const QString attributes = anchor.captured(1);

              const QRegularExpressionMatch href_match =
                  href_re.match(attributes);
              const QRegularExpressionMatch class_match =
                  class_re.match(attributes);

              if (!href_match.hasMatch() || !class_match.hasMatch())
                continue;

              const QStringList classes =
                  class_match.captured(2).split(
                      QRegularExpression(QStringLiteral("\\s+")),
                      Qt::SkipEmptyParts);

              const bool is_directory = classes.contains("djsection");
              const bool is_media = classes.contains("amixlink");

              if (!is_directory && !is_media) continue;

              const QUrl link_url = QUrl::fromEncoded(
                  href_match.captured(2).toUtf8(), QUrl::TolerantMode);

              const QUrl target_url = directory_url.resolved(link_url);

              if (target_url.scheme() != "https" ||
                  target_url.host() != "hotmixxx.com") {
                continue;
              }

              QString path = target_url.path(QUrl::FullyDecoded);

              while (path.endsWith('/')) path.chop(1);

              const QString title = path.section('/', -1);
              if (title.isEmpty()) continue;

              if (is_directory) {
                if (!target_url.path().startsWith(
                        "/IntergalacticFM/")) {
                  continue;
                }

                QStandardItem* folder = new QStandardItem(
                    IconLoader::Load("folder", IconLoader::Base), title);

                folder->setData(Type_VaultDirectory,
                                InternetModel::Role_Type);
                folder->setData(target_url, Role_DirectoryUrl);
                folder->setData(true, InternetModel::Role_CanLazyLoad);

                directory->appendRow(folder);
                continue;
              }

              if (!target_url.path().startsWith(
                      "/data/videohotmix.net/IntergalacticFM/")) {
                continue;
              }

              const QString suffix = path.section('.', -1).toLower();

              if (suffix != "mp3" && suffix != "wav" && suffix != "mp4")
                continue;

              Song song;
              song.set_valid(true);
              song.set_title(title);
              song.set_artist(tr("Intergalactic FM Vault"));
              song.set_url(target_url);

              QStandardItem* media = new QStandardItem(
                  IconLoader::Load(
                      suffix == "mp4" ? "video-x-generic"
                                      : "audio-x-generic",
                      IconLoader::Base),
                  title);

              media->setData(QVariant::fromValue(song),
                             InternetModel::Role_SongMetadata);
              media->setData(InternetModel::PlayBehaviour_SingleItem,
                             InternetModel::Role_PlayBehaviour);
              media->setData(InternetModel::Type_Track,
                             InternetModel::Role_Type);

              directory->appendRow(media);
            }
          });
}

void IntergalacticFMServiceBase::ShowContextMenu(const QPoint& global_pos) {
  if (!context_menu_) {
    context_menu_.reset(new QMenu);
    context_menu_->addActions(GetPlaylistActions());
    context_menu_->addAction(IconLoader::Load("download", IconLoader::Base),
                             tr("Open %1 in browser").arg(homepage_url_.host()),
                             this, SLOT(Homepage()));

    if (!donate_page_url_.isEmpty()) {
      context_menu_->addAction(IconLoader::Load("download", IconLoader::Base),
                               tr("Donate"), this, SLOT(Donate()));
    }

    context_menu_->addAction(IconLoader::Load("view-refresh", IconLoader::Base),
                             tr("Refresh channels"), this,
                             SLOT(ForceRefreshStreams()));
  }

  context_menu_->popup(global_pos);
}

void IntergalacticFMServiceBase::ForceRefreshStreams() {
  struct ArtworkRequest {
    QUrl stream_url;
    QUrl page_url;
  };

  StreamList list;
  QList<ArtworkRequest> artwork_requests;

  auto add_stream = [this, &list, &artwork_requests](
                        const QString& title,
                        const QString& path,
                        const QString& channel_slug) {
    QUrl url(QStringLiteral("http://radio.intergalactic.fm/") + path);
    url.setScheme(url_scheme_);

    Stream stream;
    stream.title_ = title;
    stream.dj_ = name_;
    stream.url_ = url;

    list << stream;

    artwork_requests << ArtworkRequest{
        url,
        QUrl(QStringLiteral("https://www.intergalactic.fm/channels/") +
             channel_slug)};
  };

  // Register the three live radio stations.
  add_stream(tr("Cybernetic Broadcasting System"), "1",
             "cybernetic-broadcasting-system");

  add_stream(tr("Disco Fetish"), "2", "disco-fetish");

  add_stream(tr("The Dream Machine"), "3", "the-dream-machine");

  streams_.Update(list);
  streams_.Sort();

  if (root_ && !root_->data(InternetModel::Role_CanLazyLoad).toBool()) {
    PopulateStreams();
  }

  emit StreamsChanged();

  // Discover each station's artwork independently.
  for (const ArtworkRequest& artwork_request : artwork_requests) {
    const QUrl stream_url = artwork_request.stream_url;
    const QUrl page_url = artwork_request.page_url;

    QNetworkRequest request(page_url);
    request.setTransferTimeout(15000);
    QNetworkReply* reply = network_->get(request);
    connect(reply, &QNetworkReply::finished, this,
            [this, reply, stream_url, page_url]() {
      const QNetworkReply::NetworkError error = reply->error();
      const QString error_string = reply->errorString();
      const QByteArray html = reply->readAll();
      const QUrl response_url = reply->url();

      reply->deleteLater();

      if (error != QNetworkReply::NoError) {
        qLog(Warning) << "Intergalactic FM artwork request failed:"
                      << page_url << error_string;
        return;
      }

      const QUrl artwork_url = ExtractOgImage(html, response_url);

      if (!artwork_url.isValid()) {
        qLog(Warning) << "Intergalactic FM page has no usable og:image:"
                      << page_url;
        return;
      }

      // Update the matching station without replacing the other entries.
      StreamList updated_streams = streams_;
      bool found = false;

      for (Stream& stream : updated_streams) {
        if (stream.url_ == stream_url) {
          stream.art_url_ = artwork_url;
          found = true;
          break;
        }
      }

      if (!found) return;

      streams_.Update(updated_streams);
      streams_.Sort();

      const QString artwork_path =
          artwork_url.toString(QUrl::FullyEncoded);

      // Update an already-populated Internet Services entry in place.
      if (root_) {
        for (int row = 0; row < root_->rowCount(); ++row) {
          QStandardItem* item = root_->child(row);
          if (!item) continue;

          Song song =
              item->data(InternetModel::Role_SongMetadata).value<Song>();

          if (!song.is_valid() || song.url() != stream_url) continue;

          song.set_art_automatic(artwork_path);

          item->setData(QVariant::fromValue(song),
                        InternetModel::Role_SongMetadata);
          break;
        }
      }

      // Refresh global search results with the discovered artwork.
      emit StreamsChanged();
    });
  }
}

Song IntergalacticFMServiceBase::Stream::ToSong(
    const QString& prefix) const {
  QString song_title = title_.trimmed();
  if (!song_title.startsWith(prefix)) {
    song_title = prefix + " " + song_title;
  }

  Song ret;
  ret.set_valid(true);
  ret.set_title(song_title);
  ret.set_artist(dj_);
  ret.set_url(url_);

  // Use the discovered station artwork as the automatic fallback.
  if (!art_url_.isEmpty() && art_url_.isValid() &&
      art_url_.scheme().compare(
          QLatin1String("https"), Qt::CaseInsensitive) == 0 &&
      !art_url_.host().isEmpty()) {
    ret.set_art_automatic(
        art_url_.toString(QUrl::FullyEncoded));
  }

  return ret;
}

void IntergalacticFMServiceBase::Homepage() {
  QDesktopServices::openUrl(homepage_url_);
}

void IntergalacticFMServiceBase::Donate() {
  QDesktopServices::openUrl(donate_page_url_);
}

PlaylistItem::Options IntergalacticFMServiceBase::playlistitem_options() const {
  return PlaylistItem::PauseDisabled;
}

IntergalacticFMServiceBase::StreamList IntergalacticFMServiceBase::Streams() {
  if (IsStreamListStale()) {
    metaObject()->invokeMethod(this, "ForceRefreshStreams",
                               Qt::QueuedConnection);
  }
  return streams_;
}

void IntergalacticFMServiceBase::RefreshStreams() {
  if (IsStreamListStale()) {
    ForceRefreshStreams();
    return;
  }
  PopulateStreams();
}

void IntergalacticFMServiceBase::PopulateStreams() {
  if (root_->hasChildren()) root_->removeRows(0, root_->rowCount());

  // Add the three live radio stations.
  for (const Stream& stream : streams_) {
    QStandardItem* item = new QStandardItem(
        IconLoader::Load("intergalacticfm", IconLoader::Provider), QString());
    item->setText(stream.title_);
    item->setData(QVariant::fromValue(stream.ToSong(name_)),
                  InternetModel::Role_SongMetadata);
    item->setData(InternetModel::PlayBehaviour_SingleItem,
                  InternetModel::Role_PlayBehaviour);

    root_->appendRow(item);
  }

  // Add the Hotmixxx archive.
  QStandardItem* vault = new QStandardItem(
      IconLoader::Load("folder", IconLoader::Base), tr("The Vault"));

  vault->setData(Type_VaultDirectory, InternetModel::Role_Type);
  vault->setData(
      QUrl("https://hotmixxx.com/IntergalacticFM"),
      Role_DirectoryUrl);
  vault->setData(true, InternetModel::Role_CanLazyLoad);

  root_->appendRow(vault);
}

QDataStream& operator<<(QDataStream& out,
                        const IntergalacticFMService::Stream& stream) {
  out << stream.title_ << stream.dj_ << stream.url_
      << stream.art_url_;
  return out;
}

QDataStream& operator>>(QDataStream& in,
                        IntergalacticFMService::Stream& stream) {
  in >> stream.title_ >> stream.dj_ >> stream.url_
     >> stream.art_url_;
  return in;
}

void IntergalacticFMServiceBase::ReloadSettings() {
  streams_.Load();
  streams_.Sort();
}

IntergalacticFMService::IntergalacticFMService(Application* app,
                                               InternetModel* parent)
    : IntergalacticFMServiceBase(
          app, parent, "Intergalactic FM",
          QUrl("https://www.intergalactic.fm"), QUrl(),
          IconLoader::Load("intergalacticfm", IconLoader::Provider)) {}
