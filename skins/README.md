# Skins

Right-click anywhere but a song, choose **Themes** and move down the list to try these on, or press **T** to step through them. All of them come with kWomo.

The ones with gear show it once the window is about 390 wide. Smaller than that, every skin has the simple display.

| Receiver | Teal |
|---|---|
| ![Receiver](pictures/receiver.png) | ![Teal](pictures/teal.png) |
| The one kWomo starts with: a warm cabinet and a 1970s display. | The display's color, everywhere. |

| Silver | Gunmetal |
|---|---|
| ![Silver](pictures/silver.png) | ![Gunmetal](pictures/gunmetal.png) |
| A brushed face and a light blue display. | Silver in the dark. |

| Amber | Needles |
|---|---|
| ![Amber](pictures/amber.png) | ![Needles](pictures/needles.png) |
| Black, with an amber display. | VU meters that swing the way real ones do: 300 ms to get there, then a touch too far. |

| Tuner dial | Cassette deck |
|---|---|
| ![Tuner dial](pictures/tuner-dial.png) | ![Cassette deck](pictures/cassette-deck.png) |
| The pointer is your place in the song. Drag it to tune to another part. | The tape winds from one reel to the other as you listen. |

| Reel to reel | Boombox |
|---|---|
| ![Reel to reel](pictures/reel-to-reel.png) | ![Boombox](pictures/boombox.png) |
| Ten-inch reels at 19 cm a second, with a pair of meters. | The speakers jump a little with the music. |

| CD player | Pocket player |
|---|---|
| ![CD player](pictures/cd-player.png) | ![Pocket player](pictures/pocket-player.png) |
| A number goes dark once its track has played. Press one to play it. | Black digits on a little gray screen. |

## Make your own

1. Put on the skin you want to start from, then choose **Make your own...** in the same menu. kWomo copies it into a text file in
   `~/.local/share/kwomo/skins` (`%AppData%\kwomo\skins` on Windows) and shows you where it is.
2. Change a color, save, and click back on kWomo to see it. If a line doesn't make sense, kWomo says which one.

Anything you leave out keeps its usual color, so a skin can be as short as this:

```
name       = Midnight
background = #0b1026
highlight  = #ffd166
gear       = needles
```

| Line | What it colors |
|---|---|
| `background`, `panel`, `line` | The window, the list and buttons, and the edges between them |
| `text`, `quiet text` | Titles, and the smaller things |
| `highlight`, `highlight text` | The song that's playing, and what's written on it |
| `display`, `display text`, `lamp` | The glass, what's lit on it, and the warmer lights |
| `unlit`, `meter off` | Words and lights that are off |
| `gear` | `bars`, `needles`, `tuner`, `cassette`, `reels`, `boombox`, `cd` or `pocket` |
| `dial`, `dial edge`, `dial text`, `needle`, `dial red` | Parts of the gear. Each skin's file says which |
| `zero vu` | Not a color: how loud the music has to be to put the needles on 0, where the red starts. It's in dB below the loudest a file can go, and is -6 if you leave it out. For older, quieter records, try -12 |

## Share it

Send someone the file; it goes in their `skins` folder. To have it on our [list](../SKINS-AND-MODULES.md),
[tell us about it](https://github.com/utp-products/kwomo/issues/new?template=4-a-module.yml). To have it come with kWomo, open a
[pull request](../CONTRIBUTING.md#pull-requests) that adds the file here and a picture to `pictures/`. Name it for the kind of thing it is, not a brand, and draw on your own ideas, not someone's faceplate. Text needs to
be easy to read: a contrast of 4.5 to 1 or better.
