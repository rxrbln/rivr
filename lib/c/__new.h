/* rivr C++: the allocation functions declared in every file ([basic.stc.dynamic.general]/2), for -ffreestanding
 * Copyright (C) 2026 René Rebe <rene@exactco.de>
 * SPDX-License-Identifier: GPL-2.0-only
 */
void* operator new(__SIZE_TYPE__);
void* operator new[](__SIZE_TYPE__);
void operator delete(void*) noexcept;
void operator delete[](void*) noexcept;
void operator delete(void*, __SIZE_TYPE__) noexcept;
void operator delete[](void*, __SIZE_TYPE__) noexcept;
