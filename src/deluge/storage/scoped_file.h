/*
 * Copyright © 2026 Synthstrom Audible Limited
 *
 * This file is part of The Synthstrom Audible Deluge Firmware.
 *
 * The Synthstrom Audible Deluge Firmware is free software: you can redistribute it and/or modify it under the
 * terms of the GNU General Public License as published by the Free Software Foundation,
 * either version 3 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
 * without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along with this program.
 * If not, see <https://www.gnu.org/licenses/>.
 */

#pragma once

extern "C" {
#include "fatfs/ff.h"
}

namespace deluge::storage {

/// Zero-overhead RAII wrapper for a FatFS `FIL` handle.
/// Automatically closes the file on scope exit if still open, making leaked file descriptors on
/// early return / goto / exception paths impossible.
class [[nodiscard]] ScopedFile {
public:
	ScopedFile() = default;
	ScopedFile(ScopedFile const&) = delete;
	ScopedFile& operator=(ScopedFile const&) = delete;
	ScopedFile(ScopedFile&&) = delete;
	ScopedFile& operator=(ScopedFile&&) = delete;

	~ScopedFile() { (void)close(); }

	[[nodiscard]] FRESULT open(char const* path, BYTE mode) {
		(void)close();
		FRESULT res = f_open(&fil_, path, mode);
		open_ = (res == FR_OK);
		return res;
	}

	FRESULT close() {
		if (!open_) {
			return FR_OK;
		}
		open_ = false;
		return f_close(&fil_);
	}

	[[nodiscard]] bool isOpen() const noexcept { return open_; }
	[[nodiscard]] FIL& fil() noexcept { return fil_; }
	[[nodiscard]] FIL* ptr() noexcept { return &fil_; }

private:
	FIL fil_{};
	bool open_{false};
};

} // namespace deluge::storage
