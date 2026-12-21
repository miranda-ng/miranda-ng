// SPDX-License-Identifier: AGPL-3.0-only
// Copyright © 2026 Miranda NG team
// AI-assisted (Claude, Anthropic). Based on libthreema (Threema GmbH, AGPL-3.0-only).
//
// Emoji used to visually confirm device linking (rendezvous path hash), identical to Threema
// Desktop: `apps/desktop/src/app/ui/linking/emoji-list.ts` and the English labels from
// `apps/desktop/src/translations/en/rendezvous-emoji.json`. Generated from those files.
//
// Desktop shows three emoji: `EMOJI_LIST[rph[i] % EMOJI_LIST.len()]` for i = 0, 1, 2.

/// (emoji as UTF-8 text, English description)
pub const EMOJI_LIST: [(&str, &str); 128] = [
    ("\u{1F435}", "monkey face"),
    ("\u{1F436}", "dog face"),
    ("\u{1F429}", "poodle"),
    ("\u{1F98A}", "fox"),
    ("\u{1F408}\u{200D}\u{2B1B}", "black cat"),
    ("\u{1F434}", "horse face"),
    ("\u{1F9AC}", "bison"),
    ("\u{1F42E}", "cow face"),
    ("\u{1F437}", "pig face"),
    ("\u{1F42A}", "camel"),
    ("\u{1F992}", "giraffe"),
    ("\u{1F418}", "elephant"),
    ("\u{1F42D}", "mouse face"),
    ("\u{1F430}", "rabbit face"),
    ("\u{1F43F}\u{FE0F}", "chipmunk"),
    ("\u{1F43C}", "panda"),
    ("\u{1F998}", "kangaroo"),
    ("\u{1F414}", "chicken"),
    ("\u{1F54A}\u{FE0F}", "dove"),
    ("\u{1F986}", "duck"),
    ("\u{1F9A2}", "swan"),
    ("\u{1F989}", "owl"),
    ("\u{1F9A4}", "dodo"),
    ("\u{1FAB6}", "feather"),
    ("\u{1F9A9}", "flamingo"),
    ("\u{1F438}", "frog"),
    ("\u{1F40B}", "whale"),
    ("\u{1F42C}", "dolphin"),
    ("\u{1F9AD}", "seal"),
    ("\u{1F41F}", "fish"),
    ("\u{1F41A}", "spiral shell"),
    ("\u{1FAB2}", "beetle"),
    ("\u{1F578}\u{FE0F}", "spider web"),
    ("\u{1F3F5}\u{FE0F}", "rosette"),
    ("\u{1F33B}", "sunflower"),
    ("\u{1F332}", "evergreen tree"),
    ("\u{1F33F}", "herb"),
    ("\u{2618}\u{FE0F}", "shamrock"),
    ("\u{1F349}", "watermelon"),
    ("\u{1F34B}", "lemon"),
    ("\u{1F34E}", "red apple"),
    ("\u{1F352}", "cherries"),
    ("\u{1F353}", "strawberry"),
    ("\u{1FAD0}", "blueberries"),
    ("\u{1F345}", "tomato"),
    ("\u{1F951}", "avocado"),
    ("\u{1F955}", "carrot"),
    ("\u{1F966}", "broccoli"),
    ("\u{1F344}", "mushroom"),
    ("\u{1FAD8}", "beans"),
    ("\u{1F9C2}", "salt"),
    ("\u{1F36A}", "cookie"),
    ("\u{1F36B}", "chocolate bar"),
    ("\u{2615}", "hot beverage"),
    ("\u{1F9CA}", "ice"),
    ("\u{1F962}", "chopsticks"),
    ("\u{1F5FA}\u{FE0F}", "world map"),
    ("\u{1F30B}", "volcano"),
    ("\u{1F3D5}\u{FE0F}", "camping"),
    ("\u{1F3DD}\u{FE0F}", "desert island"),
    ("\u{1F3DB}\u{FE0F}", "classical building"),
    ("\u{1F682}", "locomotive"),
    ("\u{1F69A}", "delivery truck"),
    ("\u{1F69C}", "tractor"),
    ("\u{1F6E4}\u{FE0F}", "railway track"),
    ("\u{2693}", "anchor"),
    ("\u{1F6F0}\u{FE0F}", "satellite"),
    ("\u{1F680}", "rocket"),
    ("\u{1F319}", "crescent moon"),
    ("\u{2600}\u{FE0F}", "sun"),
    ("\u{2B50}", "star"),
    ("\u{1F308}", "rainbow"),
    ("\u{2602}\u{FE0F}", "umbrella"),
    ("\u{2744}\u{FE0F}", "snowflake"),
    ("\u{2603}\u{FE0F}", "snowman"),
    ("\u{1F525}", "fire"),
    ("\u{1F4A7}", "droplet"),
    ("\u{2728}", "sparkles"),
    ("\u{1F388}", "balloon"),
    ("\u{1F380}", "ribbon"),
    ("\u{1F947}", "1st place medal"),
    ("\u{1F3C0}", "basketball"),
    ("\u{1F3D0}", "volleyball"),
    ("\u{1F3B3}", "bowling"),
    ("\u{1F3D3}", "ping pong"),
    ("\u{26F3}", "flag in hole"),
    ("\u{1F3AF}", "bullseye"),
    ("\u{1F579}\u{FE0F}", "joystick"),
    ("\u{1F9E9}", "puzzle piece"),
    ("\u{1F9F8}", "teddy bear"),
    ("\u{2660}\u{FE0F}", "spade suit"),
    ("\u{2665}\u{FE0F}", "heart suit"),
    ("\u{1F457}", "dress"),
    ("\u{1F451}", "crown"),
    ("\u{1F514}", "bell"),
    ("\u{1F3B7}", "saxophone"),
    ("\u{1F3B8}", "guitar"),
    ("\u{1F5A8}\u{FE0F}", "printer"),
    ("\u{1F4F8}", "camera with flash"),
    ("\u{1F56F}\u{FE0F}", "candle"),
    ("\u{1F4D6}", "open book"),
    ("\u{1F4E6}", "package"),
    ("\u{1F4EE}", "postbox"),
    ("\u{1F4DD}", "memo"),
    ("\u{1F4BC}", "briefcase"),
    ("\u{1F4CB}", "clipboard"),
    ("\u{1F512}", "locked"),
    ("\u{1F511}", "key"),
    ("\u{2692}\u{FE0F}", "hammer and pick"),
    ("\u{1FA83}", "boomerang"),
    ("\u{2696}\u{FE0F}", "balance scale"),
    ("\u{1F517}", "link"),
    ("\u{1FA9D}", "hook"),
    ("\u{1F52C}", "microscope"),
    ("\u{1FA91}", "chair"),
    ("\u{1F6BD}", "toilet"),
    ("\u{1F9F9}", "broom"),
    ("\u{1FAA3}", "bucket"),
    ("\u{1FAE7}", "bubbles"),
    ("\u{26AB}", "black circle"),
    ("\u{1F7E8}", "yellow square"),
    ("\u{25B6}\u{FE0F}", "play button"),
    ("\u{1F4F6}", "antenna bars"),
    ("\u{1F4A5}", "collision"),
    ("\u{1F4AC}", "speech balloon"),
    ("\u{1F4AB}", "dizzy"),
    ("\u{1F440}", "eyes"),
    ("\u{1F463}", "footprints"),
];

/// The three confirmation emoji for a rendezvous path hash, as shown by Threema Desktop.
pub fn confirmation_emoji(rph: &[u8; 32]) -> [(&'static str, &'static str); 3] {
    let pick = |byte: u8| EMOJI_LIST[usize::from(byte) % EMOJI_LIST.len()];
    [pick(rph[0]), pick(rph[1]), pick(rph[2])]
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn mapping_matches_desktop() {
        let mut rph = [0_u8; 32];
        rph[0] = 0;
        rph[1] = 4;
        rph[2] = 128 + 3;
        let emoji = confirmation_emoji(&rph);
        assert_eq!(emoji[0].1, "monkey face");
        assert_eq!(emoji[1].1, "black cat");
        assert_eq!(emoji[2].1, "fox");
    }
}
