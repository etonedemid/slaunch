Themes of the Entropy layout (Theming > UI mode > Entropy)

Theming > Entropy theme picks one, "slaunch theme" takes the colours of the theme slaunch has on.

To add one, copy a theme's folder from an Entropy desktop (~/.config/entropy/themes/NAME) into
themes/ here. slaunch reads:

  colors.toml     background, foreground, accent and red are enough
  shell.toml      its [hud] part, for exact colours of the bars and lists; it can be missing
  backgrounds/    .jpg and .png wallpapers; 1920x1080 is as large as the console shows, and larger
                  ones load slowly

One file does too, like those in themes/: NAME.toml with the same colours, and the eight of the
pixel wallpapers and the game pictures (sky), from dark to light.
