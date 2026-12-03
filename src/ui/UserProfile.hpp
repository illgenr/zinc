#pragma once

#include <QString>
#include <QStringList>

// Pure helpers for user profile pictures and colors. Avatars travel to share peers inside
// share payloads, so they are kept small and anything received is validated before storage.
namespace zinc::ui::user_profile {

inline constexpr int kAvatarSize = 64;
inline constexpr int kMaxAvatarSourceSize = 256;
inline constexpr qsizetype kMaxAvatarDataUrlLength = 64 * 1024;

// Returns dataUrl when it is a small, valid PNG data URL within kMaxAvatarSourceSize; otherwise empty.
[[nodiscard]] QString sanitized_avatar_data_url(const QString& dataUrl);
// Short content hash peers use to skip resending an unchanged picture; empty for no picture.
[[nodiscard]] QString avatar_hash(const QString& dataUrl);
// Returns a lowercase "#rrggbb" color, or empty when the input is not one.
[[nodiscard]] QString sanitized_profile_color(const QString& color);

[[nodiscard]] QStringList color_palette();
[[nodiscard]] QString random_profile_color();
// Stable palette color for a peer that has not sent a profile color.
[[nodiscard]] QString fallback_profile_color(const QString& seed);

} // namespace zinc::ui::user_profile
