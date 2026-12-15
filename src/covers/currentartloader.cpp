/* This file is part of Clementine.
   Copyright 2010-2012, 2014, David Sansome <me@davidsansome.com>
   Copyright 2014, John Maguire <john.maguire@gmail.com>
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

#include "currentartloader.h"

#include <QDir>
#include <QTemporaryFile>
#include <QUrl>

#include "core/application.h"
#include "core/player.h"
#include "covers/albumcoverloader.h"
#include "playlist/playlistmanager.h"
#include "ui/iconloader.h"

CurrentArtLoader::CurrentArtLoader(Application* app, QObject* parent)
    : QObject(parent),
      app_(app),
      temp_file_pattern_(QDir::tempPath() + "/clementine-art-XXXXXX.jpg"),
      id_(0),
      temporary_art_active_(false) {
  options_.scale_output_image_ = false;
  options_.pad_output_image_ = false;
  QIcon nocover = IconLoader::Load("nocover", IconLoader::Other);
  options_.default_output_image_ =
      nocover.pixmap(nocover.availableSizes().last()).toImage();
  connect(app_->album_cover_loader(), SIGNAL(ImageLoaded(quint64, QImage)),
          SLOT(TempArtLoaded(quint64, QImage)));
  connect(app_->playlist_manager(), SIGNAL(CurrentSongChanged(Song)),
          SLOT(LoadArt(Song)));
  connect(app_->player(), SIGNAL(Stopped()), this,
          SLOT(ClearArt()));
}

CurrentArtLoader::~CurrentArtLoader() {}

void CurrentArtLoader::LoadArt(const Song& song) {
  last_song_ = song;
  temporary_art_active_ = false;
  original_image_ = QImage();

  id_ = app_->album_cover_loader()->LoadImageAsync(options_, last_song_);
}

void CurrentArtLoader::TempArtLoaded(
    quint64 id, const QImage& image) {
  if (id != id_) return;
  id_ = 0;

  // Preserve the actual artwork, even while a kitten is displayed.
  original_image_ = image;

  if (!temporary_art_active_) {
    PublishArt(image);
  }
}

void CurrentArtLoader::SetTemporaryArt(const QImage& image) {
  if (!last_song_.is_valid() || image.isNull()) return;

  temporary_art_active_ = true;
  PublishArt(image);
}

void CurrentArtLoader::RestoreArt() {
  if (!temporary_art_active_) return;

  temporary_art_active_ = false;

  if (original_image_.isNull()) {
    LoadArt(last_song_);
    return;
  }

  PublishArt(original_image_);
}

void CurrentArtLoader::PublishArt(const QImage& image) {
  QString uri;
  QString thumbnail_uri;
  QImage thumbnail;

  temp_art_.reset();
  temp_art_thumbnail_.reset();

  if (image != options_.default_output_image_) {
    temp_art_.reset(new QTemporaryFile(temp_file_pattern_));
    temp_art_->setAutoRemove(true);
    (void)temp_art_->open();
    image.save(temp_art_->fileName(), "JPEG");

    // Scale the image down to make a thumbnail.
    temp_art_thumbnail_.reset(new QTemporaryFile(temp_file_pattern_));
    (void)temp_art_thumbnail_->open();
    temp_art_thumbnail_->setAutoRemove(true);

    thumbnail = image.scaledToHeight(
        120, Qt::SmoothTransformation);
    thumbnail.save(temp_art_thumbnail_->fileName(), "JPEG");

    uri = "file://" + temp_art_->fileName();
    thumbnail_uri = "file://" + temp_art_thumbnail_->fileName();
  }

  emit ArtLoaded(last_song_, uri, image);
  emit ThumbnailLoaded(last_song_, thumbnail_uri, thumbnail);
}

void CurrentArtLoader::ClearArt() {
  LoadArt(Song());
}
