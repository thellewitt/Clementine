/* This file is part of Clementine.
   Copyright 2012, Martin Björklund <mbj4668@gmail.com>
   Copyright 2018, Jonas Kvinge <jonas@jkvinge.net>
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

#include "discogscoverprovider.h"

#include <QByteArray>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QJsonValue>
#include <QList>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPair>
#include <QStringList>
#include <QUrl>
#include <QUrlQuery>
#include <QVariant>

#include "core/closure.h"
#include "core/logging.h"
#include "core/network.h"
#include "core/utilities.h"

const char* DiscogsCoverProvider::kUrlSearch =
    "https://api.discogs.com/database/search";

const char* DiscogsCoverProvider::kAccessKeyB64 =
    "YVR4Yk5JTnlmUkhFY0pTaldid2c=";

const char* DiscogsCoverProvider::kSecretKeyB64 =
    "QkJNb2tMVXVUVFhSRWRUVmZDc0ZGamZmSWRjdHZRVno=";

DiscogsCoverProvider::DiscogsCoverProvider(QObject* parent)
    : CoverProvider("Discogs", false, parent),
      network_(new NetworkAccessManager(this)) {}

DiscogsCoverProvider::~DiscogsCoverProvider() {
  const QList<DiscogsCoverSearchContext*> contexts =
      requests_search_.values();

  requests_search_.clear();

  for (DiscogsCoverSearchContext* s_ctx : contexts) {
    if (!s_ctx) continue;

    QPointer<QNetworkReply> reply = s_ctx->reply;

    delete s_ctx;

    if (reply) {
      reply->abort();
    }
  }
}

bool DiscogsCoverProvider::StartSearch(const QString& artist,
                                       const QString& album, int s_id) {
  // Prevent an older request with a reused ID from surviving.
  if (requests_search_.contains(s_id)) {
    CancelSearch(s_id);
  }

  DiscogsCoverSearchContext* s_ctx = new DiscogsCoverSearchContext;

  s_ctx->id = s_id;
  s_ctx->artist = artist.trimmed();
  s_ctx->album = album.trimmed();

  s_ctx->title = s_ctx->artist;
  if (!s_ctx->album.isEmpty()) {
    if (!s_ctx->title.isEmpty()) {
      s_ctx->title += " - ";
    }

    s_ctx->title += s_ctx->album;
  }

  requests_search_.insert(s_id, s_ctx);

  SendSearchRequest(s_ctx);

  return true;
}

void DiscogsCoverProvider::CancelSearch(int id) {
  DiscogsCoverSearchContext* s_ctx = requests_search_.take(id);
  if (!s_ctx) return;

  QPointer<QNetworkReply> reply = s_ctx->reply;

  delete s_ctx;

  if (reply) {
    reply->abort();
  }
}

void DiscogsCoverProvider::SendSearchRequest(
    DiscogsCoverSearchContext* s_ctx) {
  typedef QPair<QString, QString> Arg;
  typedef QList<Arg> ArgList;

  typedef QPair<QByteArray, QByteArray> EncodedArg;

  ArgList args =
      ArgList() << Arg("key", QByteArray::fromBase64(kAccessKeyB64))
                << Arg("secret", QByteArray::fromBase64(kSecretKeyB64));

  args.append(Arg("type", "release"));

  if (!s_ctx->artist.isEmpty()) {
    args.append(Arg("artist", s_ctx->artist.toLower()));
  }

  if (!s_ctx->album.isEmpty()) {
    args.append(Arg("release_title", s_ctx->album.toLower()));
  }

  QUrl url(kUrlSearch);
  QUrlQuery url_query;
  QStringList query_items;

  // Encode the arguments.
  for (const Arg& arg : args) {
    EncodedArg encoded_arg(QUrl::toPercentEncoding(arg.first),
                           QUrl::toPercentEncoding(arg.second));

    query_items << QString(encoded_arg.first + "=" + encoded_arg.second);

    url_query.addQueryItem(encoded_arg.first, encoded_arg.second);
  }

  // Sign the request.
  const QByteArray data_to_sign =
      QString("GET\n%1\n%2\n%3")
          .arg(url.host(), url.path(), query_items.join("&"))
          .toUtf8();

  const QByteArray signature(
      Utilities::HmacSha256(
          QByteArray::fromBase64(kSecretKeyB64), data_to_sign));

  url_query.addQueryItem(
      "Signature", QUrl::toPercentEncoding(signature.toBase64()));

  url.setQuery(url_query);

  QNetworkReply* reply = network_->get(QNetworkRequest(url));

  s_ctx->reply = reply;

  NewClosure(reply, SIGNAL(finished()), this,
             SLOT(HandleSearchReply(QNetworkReply*, int)),
             reply, s_ctx->id);
}

void DiscogsCoverProvider::HandleSearchReply(QNetworkReply* reply,
                                             int s_id) {
  if (!reply) return;

  // Verify that this reply still belongs to the active search.
  const auto it = requests_search_.constFind(s_id);

  if (it == requests_search_.constEnd() ||
      !it.value() ||
      it.value()->reply != reply) {
    reply->deleteLater();
    return;
  }

  DiscogsCoverSearchContext* s_ctx = it.value();

  // Capture the response before scheduling the reply for deletion.
  const QByteArray payload = reply->readAll();

  const QNetworkReply::NetworkError network_error = reply->error();

  const int status =
      reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();

  const QString content_type =
      reply->header(QNetworkRequest::ContentTypeHeader).toString();

  const QString error_string = reply->errorString();

  reply->deleteLater();
  s_ctx->reply = nullptr;

  // Validate the network response before parsing JSON.
  if (network_error != QNetworkReply::NoError || status != 200) {
    qLog(Warning) << "Discogs: Search request failed:"
                  << "HTTP" << status
                  << "error" << network_error
                  << "message" << error_string
                  << "content type" << content_type
                  << "bytes" << payload.size();

    EndSearch(s_ctx);
    return;
  }

  QJsonParseError parse_error;

  const QJsonDocument json_doc =
      QJsonDocument::fromJson(payload, &parse_error);

  if (parse_error.error != QJsonParseError::NoError ||
      !json_doc.isObject()) {
    qLog(Error) << "Discogs: Failed to parse search response:"
                << parse_error.errorString()
                << "offset" << parse_error.offset
                << "content type" << content_type
                << "bytes" << payload.size();

    EndSearch(s_ctx);
    return;
  }

  const QJsonObject json_obj = json_doc.object();

  const QJsonValue results_value =
      json_obj.value(QStringLiteral("results"));

  if (!results_value.isArray()) {
    qLog(Info) << "Discogs: Search response contains no results array.";

    EndSearch(s_ctx);
    return;
  }

  constexpr int kMaxImageCandidates = 8;

  const QJsonArray results = results_value.toArray();

  int added = 0;

  for (const QJsonValue& value : results) {
    if (added >= kMaxImageCandidates) break;

    if (!value.isObject()) continue;

    const QJsonObject result = value.toObject();

    const QString result_type =
        result.value(QStringLiteral("type")).toString();

    if (!result_type.isEmpty() &&
        result_type.compare(QLatin1String("release"),
                            Qt::CaseInsensitive) != 0) {
      continue;
    }

    const QString cover_url =
        result.value(QStringLiteral("cover_image")).toString().trimmed();

    if (cover_url.isEmpty()) continue;

    const QUrl image_url(cover_url, QUrl::StrictMode);

    if (!image_url.isValid() ||
        image_url.isEmpty() ||
        image_url.host().isEmpty()) {
      continue;
    }

    const QString scheme = image_url.scheme().toLower();

    if (scheme != QLatin1String("https") &&
        scheme != QLatin1String("http")) {
      continue;
    }

    const QString host = image_url.host().toLower();

    if (host != QLatin1String("discogs.com") &&
        !host.endsWith(QLatin1String(".discogs.com"))) {
      continue;
    }

    CoverSearchResult cover_result;

    cover_result.description =
        result.value(QStringLiteral("title")).toString().trimmed();

    if (cover_result.description.isEmpty()) {
      cover_result.description = s_ctx->title;
    }

    cover_result.image_url = image_url;

    s_ctx->results.append(cover_result);

    ++added;
  }

  qLog(Debug) << "Discogs: Added" << added
              << "image candidates for" << s_ctx->title
              << "from" << results.size() << "search results";

  EndSearch(s_ctx);
}

void DiscogsCoverProvider::EndSearch(
    DiscogsCoverSearchContext* s_ctx) {
  if (!s_ctx) return;

  const auto it = requests_search_.find(s_ctx->id);

  // Ignore stale or already-completed search contexts.
  if (it == requests_search_.end() || it.value() != s_ctx) {
    return;
  }

  requests_search_.erase(it);

  const int search_id = s_ctx->id;
  const CoverSearchResults results = s_ctx->results;

  delete s_ctx;

  emit SearchFinished(search_id, results);
}
