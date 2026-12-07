import DyneTheme from '@dyne/vite-theme/vitepress'
import { h } from 'vue'
import DefaultTheme from 'vitepress/theme-without-fonts'
import './site.css'

function credits() {
  return h('footer', { class: 'credits' }, [
    h('p', 'Copyright (C) 2001-2026 by Dyne.org foundation'),
    h('p', ['Designed, written and maintained by Denis Roio ', h('a', { href: 'mailto:jaromil@dyne.org' }, '<jaromil@dyne.org>')])
  ])
}

export default {
  extends: DyneTheme,
  Layout: () => h(DefaultTheme.Layout, null, { 'layout-bottom': credits })
}
