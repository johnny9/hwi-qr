#pragma once

#include "account.h"

#include <QString>

namespace hwiqr {

[[nodiscard]] QString descriptorChecksum(const QString& descriptor);
[[nodiscard]] QString descriptorFor(const AccountRecord& account, bool internal);

} // namespace hwiqr
