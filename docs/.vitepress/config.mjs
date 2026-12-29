import { defineConfig } from "vitepress";

// The folder the site is served from. The Docs workflow sets it to /<repository-name>/ for GitHub Pages.
const base = process.env.DOCS_BASE || "/";

const sport = (text, base, pages = []) => ({
    text,
    collapsed: true,
    items: [{ text: "Overview", link: `${base}/` }, ...pages.map(([t, p]) => ({ text: t, link: `${base}/${p}` }))],
});

export default defineConfig({
    title: "ViiSports Resort",
    description: "An unofficial VR port of Wii Sports Resort for PC VR and Quest. Bring your own disc.",
    lang: "en-US",
    base,
    srcExclude: ["**/_*.md", "**/README.md"],
    head: [["link", { rel: "icon", type: "image/svg+xml", href: `${base}branding/mark.svg` }]],
    themeConfig: {
        logo: "/branding/mark.svg",
        search: { provider: "local" },
        nav: [
            { text: "Goal", link: "/about/goal" },
            { text: "Desktop builder", link: "/guide/builder" },
            { text: "Sports", link: "/sports/" },
            { text: "Technical", link: "/technical/" },
            { text: "0.1.1 beta", link: "/about/changelog" },
        ],
        socialLinks: [{ icon: "github", link: "https://github.com/meponderR/ViiSportsResort" }],
        sidebar: [
            {
                text: "Start here",
                items: [
                    { text: "Goal of the project", link: "/about/goal" },
                    { text: "Quick start", link: "/guide/builder#quick-start" },
                    { text: "The desktop builder", link: "/guide/builder" },
                    { text: "Playing: setup and controls", link: "/guide/playing" },
                    { text: "Recording the game", link: "/guide/recording" },
                    { text: "Manual building", link: "/guide/building" },
                    { text: "Release notes", link: "/about/changelog" },
                    { text: "Credits", link: "/about/credits" },
                ],
            },
            {
                text: "Sports",
                items: [
                    { text: "Status of every sport", link: "/sports/" },
                    sport("Swordplay", "/sports/swordplay", [
                        ["Duel", "duel"],
                        ["Speed Slice", "speed-slice"],
                        ["Showdown", "showdown"],
                    ]),
                    sport("Golf", "/sports/golf"),
                    sport("Table Tennis", "/sports/table-tennis", [
                        ["Match", "match"],
                        ["Return Challenge", "return-challenge"],
                    ]),
                    sport("Frisbee", "/sports/frisbee", [
                        ["Frisbee Dog", "dog"],
                        ["Frisbee Golf", "golf"],
                    ]),
                    sport("Basketball", "/sports/basketball", [
                        ["3-Point Contest", "three-point-contest"],
                        ["Pickup Game", "pickup-game"],
                    ]),
                    sport("Bowling", "/sports/bowling", [
                        ["10-Pin", "10-pin"],
                        ["100-Pin", "100-pin"],
                    ]),
                    sport("Archery", "/sports/archery"),
                    sport("Wakeboarding", "/sports/wakeboarding"),
                    sport("Power Cruising", "/sports/power-cruising"),
                    sport("Canoeing", "/sports/canoeing"),
                    sport("Cycling", "/sports/cycling"),
                    sport("Air Sports", "/sports/air-sports", [
                        ["Skydiving", "skydiving"],
                        ["Island Flyover", "island-flyover"],
                    ]),
                    { text: "Menus", link: "/sports/menus" },
                ],
            },
            {
                text: "Technical writeup",
                items: [
                    { text: "Wii Sports Resort, from the inside", link: "/technical/" },
                    { text: "Recompilation and runtime", link: "/technical/recompilation" },
                    { text: "How the VR layer works", link: "/technical/vr" },
                    { text: "Discoveries", link: "/technical/discoveries" },
                    { text: "Hooks and scene IDs", link: "/technical/hooks" },
                    { text: "Where each change lives", link: "/technical/code-map" },
                    { text: "Quest standalone", link: "/technical/quest" },
                ],
            },
        ],
        outline: [2, 3],
        footer: {
            message: "Made entirely by AI. Not affiliated with or endorsed by Nintendo. GPL-3.0.",
            copyright: "ViiSports Resort by meponder",
        },
    },
});
