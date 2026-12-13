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

#ifndef COVERS_DISCOGSCOVERPROVIDER_H
#define COVERS_DISCOGSCOVERPROVIDER_H

#include <QHash>
#include <QNetworkReply>
#include <QPointer>
#include <QString>

#include "coverprovider.h"

class QNetworkAccessManager;

// This struct represents a single Discogs search request.
struct DiscogsCoverSearchContext {
  int id;

  QString artist;
  QString album;
  QString title;

  QPointer<QNetworkReply> reply;

  CoverSearchResults results;
};

class DiscogsCoverProvider : public CoverProvider {
  Q_OBJECT

 public:
  explicit DiscogsCoverProvider(QObject* parent = nullptr);
  ~DiscogsCoverProvider() override;

  bool StartSearch(const QString& artist, const QString& album, int s_id);
  void CancelSearch(int id);

 private slots:
  void HandleSearchReply(QNetworkReply* reply, int s_id);

 private:
  static const char* kUrlSearch;
  static const char* kAccessKeyB64;
  static const char* kSecretKeyB64;

  QNetworkAccessManager* network_;

  QHash<int, DiscogsCoverSearchContext*> requests_search_;

  void SendSearchRequest(DiscogsCoverSearchContext* s_ctx);
  void EndSearch(DiscogsCoverSearchContext* s_ctx);
};

#endif  // COVERS_DISCOGSCOVERPROVIDER_H
