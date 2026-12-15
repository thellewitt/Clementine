/* This file is part of Clementine.
   Copyright 2010-2012, 2014, John Maguire <john.maguire@gmail.com>
   Copyright 2012, David Sansome <me@davidsansome.com>
   Copyright 2013, Arnaud Bienner <arnaud.bienner@gmail.com>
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

#include "kittenloader.h"

KittenLoader::KittenLoader(QObject* parent)
    : AlbumCoverLoader(parent) {}

quint64 KittenLoader::LoadKitten(
    const AlbumCoverLoaderOptions& options) {
  // Fetch a random kitten from CATAAS.
  return AlbumCoverLoader::LoadImageAsync(
      options,
      QString(),
      QStringLiteral("https://cataas.com/cat/kitten"),
      QString(),
      QImage());
}
