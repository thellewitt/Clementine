/* This file is part of Clementine.
   Copyright 2026, Triala Boomdeay <bradfordspencer03@gmail.com>

   Clementine is free software: you can redistribute it and/or modify
   it under the terms of the GNU General Public License as published by
   the Free Software Foundation, either version 3 of the License, or
   (at your option) any later version.
*/

#ifndef INTERNET_IHEART_IHEARTMETADATAADAPTER_H_
#define INTERNET_IHEART_IHEARTMETADATAADAPTER_H_

#include <QByteArray>
#include <QObject>
#include <QUrl>

#include "core/song.h"

class NetworkAccessManager;
class QNetworkReply;
class QTimer;

class IHeartMetadataAdapter : public QObject {
  Q_OBJECT

 public:
  explicit IHeartMetadataAdapter(QObject* parent = nullptr);
  ~IHeartMetadataAdapter() override;

  bool Start(const QUrl& stream_url, const QUrl& original_url);
  void Stop();

  bool IsActive() const;

 signals:
  void StreamMetadataFound(const QUrl& original_url, const Song& song);

 private:
  static int ExtractStationId(const QUrl& stream_url);

  void Poll();
  void ParseTrackHistory(const QByteArray& payload);

 private:
  NetworkAccessManager* network_;
  QTimer* poll_timer_;
  QNetworkReply* current_reply_;

  QUrl stream_url_;
  QUrl original_url_;
  QUrl track_history_url_;

  qint64 last_track_id_;
  qint64 last_track_start_time_;
};

#endif  // INTERNET_IHEART_IHEARTMETADATAADAPTER_H_
