/* This file is part of Clementine.
   Copyright 2010, David Sansome <me@davidsansome.com>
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

#include "ui/albumcoverchoicecontroller.h"

#include <QAction>
#include <QDialog>
#include <QDragEnterEvent>
#include <QFileDialog>
#include <QGuiApplication>
#include <QImageReader>
#include <QImageWriter>
#include <QLabel>
#include <QList>
#include <QMenu>
#include <QMimeData>
#include <QMimeDatabase>
#include <QScreen>
#include <QUrl>
#include <QWindow>

#include "core/application.h"
#include "core/logging.h"
#include "core/utilities.h"
#include "covers/albumcoverfetcher.h"
#include "covers/albumcoverloader.h"
#include "covers/currentartloader.h"
#include "library/librarybackend.h"
#include "playlist/playlist.h"
#include "playlist/playlistmanager.h"
#include "ui/albumcovermanager.h"
#include "ui/albumcoversearcher.h"
#include "ui/coverfromurldialog.h"
#include "ui/iconloader.h"

QStringList AlbumCoverChoiceController::LoadImageMimeTypeFilters() {
  QStringList filters;
  for (const QByteArray& mime : QImageReader::supportedMimeTypes()) {
    filters.append(QString::fromLatin1(mime));
  }
  filters.append(QStringLiteral("application/octet-stream"));
  return filters;
}

QStringList AlbumCoverChoiceController::SaveImageMimeTypeFilters() {
  QStringList filters;
  for (const QByteArray& mime : QImageWriter::supportedMimeTypes()) {
    filters.append(QString::fromLatin1(mime));
  }
  filters.append(QStringLiteral("application/octet-stream"));
  return filters;
}

AlbumCoverChoiceController::AlbumCoverChoiceController(QWidget* parent)
    : QWidget(parent),
      app_(nullptr),
      cover_searcher_(nullptr),
      cover_fetcher_(nullptr),
      save_file_dialog_(nullptr),
      cover_from_url_dialog_(nullptr),
      album_cover_popup_(nullptr) {
  cover_from_file_ =
      new QAction(IconLoader::Load("document-open", IconLoader::Base),
                  tr("Load cover from disk..."), this);
  cover_to_file_ =
      new QAction(IconLoader::Load("document-save", IconLoader::Base),
                  tr("Save cover to disk..."), this);
  cover_from_url_ = new QAction(IconLoader::Load("download", IconLoader::Base),
                                tr("Load cover from URL..."), this);
  search_for_cover_ =
      new QAction(IconLoader::Load("edit-find", IconLoader::Base),
                  tr("Search for album covers..."), this);
  unset_cover_ = new QAction(IconLoader::Load("list-remove", IconLoader::Base),
                             tr("Unset cover"), this);
  show_cover_ = new QAction(IconLoader::Load("zoom-in", IconLoader::Base),
                            tr("Show fullsize..."), this);

  search_cover_auto_ = new QAction(tr("Search automatically"), this);
  search_cover_auto_->setCheckable(true);
  search_cover_auto_->setChecked(false);

  separator_ = new QAction(this);
  separator_->setSeparator(true);
}

AlbumCoverChoiceController::~AlbumCoverChoiceController() {}

void AlbumCoverChoiceController::SetApplication(Application* app) {
  app_ = app;

  cover_fetcher_ = new AlbumCoverFetcher(app_->cover_providers(), this);
  cover_searcher_ = new AlbumCoverSearcher(QIcon(":/nocover.png"), app, this);
  cover_searcher_->Init(cover_fetcher_);

  connect(cover_fetcher_,
          SIGNAL(AlbumCoverFetched(quint64, QImage, CoverSearchStatistics)),
          this,
          SLOT(AlbumCoverFetched(quint64, QImage, CoverSearchStatistics)));
}

QList<QAction*> AlbumCoverChoiceController::GetAllActions() {
  return QList<QAction*>() << cover_from_file_ << cover_to_file_ << separator_
                           << cover_from_url_ << search_for_cover_
                           << unset_cover_ << show_cover_;
}

QString AlbumCoverChoiceController::LoadCoverFromFile(Song* song) {
  if (!song || !song->is_valid()) return QString();

  QFileDialog dialog(this, tr("Load cover from disk"),
                     GetInitialPathForFileDialog(*song, QString()));

  dialog.setFileMode(QFileDialog::ExistingFile);
  dialog.setMimeTypeFilters(LoadImageMimeTypeFilters());

  if (dialog.exec() != QDialog::Accepted) return QString();

  const QString cover = dialog.selectedFiles().value(0);
  if (cover.isEmpty()) return QString();

  const QImage image(cover);
  if (image.isNull()) return QString();

  // SaveCover validates stream identity against the current playlist.
  return SaveCover(song, cover) ? cover : QString();
}

void AlbumCoverChoiceController::SaveCoverToFile(const Song& song,
                                                 const QImage& image) {
  QString initial_file_name =
      "/" +
      (song.effective_album().isEmpty() ? tr("Unknown")
                                        : song.effective_album()) +
      ".jpg";

  QFileDialog dialog(this, tr("Save album cover"),
                     GetInitialPathForFileDialog(song, initial_file_name));

  dialog.setAcceptMode(QFileDialog::AcceptSave);
  dialog.setFileMode(QFileDialog::AnyFile);
  dialog.setMimeTypeFilters(SaveImageMimeTypeFilters());

  if (dialog.exec() != QDialog::Accepted) return;

  QString save_filename = dialog.selectedFiles().value(0);
  if (save_filename.isEmpty()) return;

  // Determine the requested image format.
  QString suffix = QFileInfo(save_filename).suffix().toLower();

  // Use the selected MIME type's preferred suffix when none was supplied.
  if (suffix.isEmpty()) {
    QMimeDatabase mime_database;
    suffix = mime_database.mimeTypeForName(
        dialog.selectedMimeTypeFilter()).preferredSuffix().toLower();

    if (suffix.isEmpty()) {
      suffix = QStringLiteral("jpg");
    }

    if (save_filename.endsWith('.')) {
      save_filename.chop(1);
    }

    save_filename += "." + suffix;
  }

  QByteArray format = suffix.toLatin1();

  // Fall back to JPEG if the requested format isn't supported.
  const QList<QByteArray> supported_formats =
      QImageWriter::supportedImageFormats();

  if (!supported_formats.contains(format)) {
    save_filename.chop(suffix.size() + 1);
    save_filename += ".jpg";
    format = QByteArrayLiteral("jpg");
  }

  image.save(save_filename, format.constData());
}

QString AlbumCoverChoiceController::GetInitialPathForFileDialog(
    const Song& song, const QString& filename) {
  // art automatic is first to show user which cover the album may be
  // using now; the song is using it if there's no manual path but we
  // cannot use manual path here because it can contain cached paths
  if (!song.art_automatic().isEmpty() && !song.has_embedded_cover()) {
    return song.art_automatic();

    // if no automatic art, start in the song's folder
  } else if (!song.url().isEmpty() && song.url().toLocalFile().contains('/')) {
    return song.url().toLocalFile().section('/', 0, -2) + filename;

    // fallback - start in home
  } else {
    return QDir::home().absolutePath() + filename;
  }
}

QString AlbumCoverChoiceController::LoadCoverFromURL(Song* song) {
  if (!song || !song->is_valid()) return QString();

  if (!cover_from_url_dialog_) {
    cover_from_url_dialog_ = new CoverFromURLDialog(this);
  }

  const QImage image = cover_from_url_dialog_->Exec();
  if (image.isNull()) return QString();

  const QString cover =
      SaveCoverInCache(song->artist(), song->album(), image);

  if (cover.isEmpty() || !SaveCover(song, cover))
    return QString();

  return cover;
}

QString AlbumCoverChoiceController::SearchForCover(Song* song) {
  if (!song || !song->is_valid()) return QString();

  // Search using the effective artist and album.
  // Cache using the Song's original artist and album.
  const QImage image = cover_searcher_->Exec(
      song->effective_albumartist(), song->effective_album());

  if (image.isNull()) return QString();

  const QString cover =
      SaveCoverInCache(song->artist(), song->album(), image);

  if (cover.isEmpty() || !SaveCover(song, cover))
    return QString();

  return cover;
}

QString AlbumCoverChoiceController::UnsetCover(Song* song) {
  const QString cover = Song::kManuallyUnsetCover;

  return SaveCover(song, cover) ? cover : QString();
}

bool AlbumCoverChoiceController::ToggleCover(const Song& song) {
  if (album_cover_popup_ != nullptr) {
    album_cover_popup_->accept();
    album_cover_popup_ = nullptr;
    return false;
  }

  album_cover_popup_ = ShowCoverPrivate(song);

  // keep track of our window to prevent endless stacking
  connect(album_cover_popup_, SIGNAL(finished(int)), this,
          SLOT(AlbumCoverPopupClosed()));

  return true;
}

void AlbumCoverChoiceController::ShowCover(const Song& song) {
  ShowCoverPrivate(song);
}

QDialog* AlbumCoverChoiceController::ShowCoverPrivate(const Song& song) {
  QDialog* dialog = new QDialog(this);
  dialog->setAttribute(Qt::WA_DeleteOnClose, true);

  // Use (Album)Artist - Album as the window title
  QString title_text(song.effective_albumartist());
  if (!song.effective_album().isEmpty())
    title_text += " - " + song.effective_album();

  QLabel* label = new QLabel(dialog);
  label->setPixmap(AlbumCoverLoader::TryLoadPixmap(
      song.art_automatic(), song.art_manual(), song.url().toLocalFile()));

  // add (WxHpx) to the title before possibly resizing
  title_text += " (" + QString::number(label->pixmap().width()) + "x" +
                QString::number(label->pixmap().height()) + "px)";

  // if the cover is larger than the screen, resize the window
  // 85% seems to be enough to account for title bar and taskbar etc.
#if (QT_VERSION >= QT_VERSION_CHECK(5, 14, 0))
  QScreen* screen = QWidget::screen();
#else
  QScreen* screen =
      (window() && window()->windowHandle() ? window()->windowHandle()->screen()
                                            : QGuiApplication::primaryScreen());
#endif

  QRect screenGeometry = screen->availableGeometry();
  int desktop_height = screenGeometry.height();
  int desktop_width = screenGeometry.width();

  // resize differently if monitor is in portrait mode
  if (desktop_width < desktop_height) {
    const int new_width = (double)desktop_width * 0.95;
    if (new_width < label->pixmap().width()) {
      label->setPixmap(
          label->pixmap().scaledToWidth(new_width, Qt::SmoothTransformation));
    }
  } else {
    const int new_height = (double)desktop_height * 0.85;
    if (new_height < label->pixmap().height()) {
      label->setPixmap(
          label->pixmap().scaledToHeight(new_height, Qt::SmoothTransformation));
    }
  }

  dialog->setWindowTitle(title_text);
  dialog->setFixedSize(label->pixmap().size());
  dialog->show();

  return dialog;
}

void AlbumCoverChoiceController::AlbumCoverPopupClosed() {
  album_cover_popup_ = nullptr;
}

void AlbumCoverChoiceController::SearchCoverAutomatically(const Song& song) {
  const quint64 id = cover_fetcher_->FetchAlbumCover(
      song.effective_albumartist(), song.effective_album(), false);

  cover_fetching_tasks_[id] = song;
}

void AlbumCoverChoiceController::AlbumCoverFetched(
    quint64 id, const QImage& image, const CoverSearchStatistics&) {
  auto it = cover_fetching_tasks_.find(id);
  if (it == cover_fetching_tasks_.end()) return;

  Song song = it.value();
  cover_fetching_tasks_.erase(it);

  if (!image.isNull()) {
    const QString cover =
        SaveCoverInCache(song.artist(), song.album(), image);

    if (!cover.isEmpty()) {
      SaveCover(&song, cover);
    }
  }

  if (cover_fetching_tasks_.isEmpty()) {
    emit AutomaticCoverSearchDone();
  }
}

bool AlbumCoverChoiceController::SaveCover(Song* song,
                                            const QString& cover) {
  if (!song || !song->is_valid() || cover.isEmpty()) return false;

  Song updated = *song;
  bool current_stream_updated = false;

  if (updated.is_stream()) {
    Playlist* playlist = app_->playlist_manager()->active();
    if (!playlist) return false;

    const Song current = playlist->current_item_metadata();

    if (!current.is_stream() ||
        current.url() != updated.url() ||
        current.artist() != updated.artist() ||
        current.title() != updated.title() ||
        current.album() != updated.album()) {
      return false;
    }

    updated = current;
    updated.set_art_manual(cover);

    if (!playlist->SetStreamArt(updated)) return false;

    current_stream_updated = true;
  } else if (updated.id() != -1) {
    updated.set_art_manual(cover);

    app_->library_backend()->UpdateManualAlbumArtAsync(
        updated.artist(), updated.albumartist(), updated.album(), cover);
  } else {
    return false;
  }

  *song = updated;

  const Song& current = app_->current_art_loader()->last_song();

  const bool same_current_track =
      updated.url() == current.url() &&
      updated.artist() == current.artist() &&
      updated.title() == current.title() &&
      updated.album() == current.album();

  if (current_stream_updated || same_current_track) {
    app_->current_art_loader()->LoadArt(updated);
  }

  return true;
}

QString AlbumCoverChoiceController::SaveCoverInCache(
    const QString& artist, const QString& album, const QImage& image) {
  if (image.isNull()) return QString();

  const QString cache_dir = AlbumCoverLoader::ImageCacheDir();

  if (!QDir().mkpath(cache_dir)) return QString();

  const QByteArray hash =
      Utilities::Sha1CoverHash(artist, album).toHex();
  QString filename = QString::fromLatin1(hash);
  filename += QStringLiteral(".jpg");

  const QString path = QDir(cache_dir).filePath(filename);

  if (!image.save(path, "JPG")) return QString();

  return path;
}

bool AlbumCoverChoiceController::IsReadableImageFile(
    const QString& filename) {
  return !filename.isEmpty() &&
         !QImageReader::imageFormat(filename).isEmpty();
}

bool AlbumCoverChoiceController::CanAcceptDrag(const QDragEnterEvent* e) {
  for (const QUrl& url : e->mimeData()->urls()) {
    const QString filename = url.toLocalFile();
    if (IsReadableImageFile(filename)) return true;
  }
  return e->mimeData()->hasImage();
}

QString AlbumCoverChoiceController::SaveCover(
    Song* song, const QDropEvent* e) {
  if (!song || !e || !song->is_valid()) return QString();

  for (const QUrl& url : e->mimeData()->urls()) {
    const QString filename = url.toLocalFile();

    if (IsReadableImageFile(filename)) {
      return SaveCover(song, filename) ? filename : QString();
    }
  }

  if (e->mimeData()->hasImage()) {
    const QImage image =
        qvariant_cast<QImage>(e->mimeData()->imageData());

    if (!image.isNull()) {
      const QString cover_path =
          SaveCoverInCache(song->artist(), song->album(), image);

      if (cover_path.isEmpty()) return QString();

      return SaveCover(song, cover_path) ? cover_path : QString();
    }
  }

  return QString();
}
