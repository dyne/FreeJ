import { defineConfig } from 'vitepress'

const guide = [
  { text: 'Install the mixer', link: '/guide/start' },
  { text: 'Mix a live show', link: '/guide/live' },
  { text: 'Edit, mix and title', link: '/guide/edit' },
  { text: 'Moving to v2', link: '/guide/migration' },
  { text: 'History and credits', link: '/guide/history' }
]

export default defineConfig({
  title: 'FreeJ video mixer',
  description: 'A live video editor and compositor from Dyne.org, with tools for post-production mixing and titling.',
  base: process.env.BASE_PATH || '/',
  srcExclude: ['README.md', 'vendor/**'],
  vite: { ssr: { noExternal: ['@dyne/vite-theme'] } },
  themeConfig: {
    logo: '/dyne-mark.svg',
    nav: [
      { text: 'Guide', link: '/guide/start', activeMatch: '/guide/(start|live|edit|migration)' },
      { text: 'History', link: '/guide/history' }
    ],
    sidebar: { '/guide/': [{ text: 'FreeJ video mixer', items: guide }] },
    search: { provider: 'local' },
    socialLinks: [{ icon: 'github', link: 'https://github.com/dyne/FreeJ' }]
  }
})
