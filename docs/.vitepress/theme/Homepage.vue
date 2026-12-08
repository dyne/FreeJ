<script setup>
import { ref } from 'vue'
import { withBase } from 'vitepress'
import InstallCommand from './InstallCommand.md'
import fingerprint from '../../assets/fingerprint.png'
import archive from '../../assets/mask-sospesa-psico.jpg'
import river from '../../assets/river.webp'
import piksel from '../../assets/freej-at-piksel2005.jpg'

const frames = [
  { name: 'Two-ink print', medium: 'Scripted geometry', src: fingerprint, alt: 'Overlapping rust and charcoal fingerprint ridges on a pale field.' },
  { name: 'River at dawn', medium: 'Interview edit', src: river, alt: 'An illustrated frame from the River at dawn interview edit.' },
  { name: 'Simura', medium: 'Archive effect', src: archive, alt: 'A mirrored mask from the early FreeJ Simura filter demonstration.' }
]
const selected = ref(0)
</script>

<template>
  <main class="front">
    <section class="opening">
      <div class="intro">
        <p class="foundry">Dyne.org software foundry <span>/</span> Since 2001</p>
        <h1>FreeJ<br><span>video mixer</span></h1>
        <p class="lead">A live video editor and compositor for the stage, and a post-production tool for mixing pictures, sound and titles.</p>
        <section class="quick-install" aria-labelledby="install-heading">
          <h2 id="install-heading">Install on Linux x86_64</h2>
          <div class="vp-doc"><InstallCommand /></div>
        </section>
        <div class="actions">
          <a class="primary" :href="withBase('/guide/start.html')">Installation guide <span aria-hidden="true">↗</span></a>
          <a :href="withBase('/guide/live.html')">Mix a live show</a>
        </div>
      </div>
      <figure class="monitor">
        <div class="rail"><span>Picture monitor</span><span>FreeJ / {{ String(selected + 1).padStart(2, '0') }}</span></div>
        <div class="picture"><img :src="frames[selected].src" :alt="frames[selected].alt" width="800" height="450"></div>
        <figcaption aria-live="polite">{{ frames[selected].name }} <span>{{ frames[selected].medium }}</span></figcaption>
        <div class="selector" role="group" aria-label="Select a picture for the monitor">
          <button v-for="(frame, i) in frames" :key="frame.name" type="button" :aria-pressed="selected === i" @click="selected = i">
            <img :src="frame.src" alt="">{{ frame.name }}
          </button>
        </div>
      </figure>
    </section>
    <section class="workflows">
      <h2>At the mixer</h2>
      <div class="routes">
        <article><h3>Play the layers</h3><p>Place a moving inset over a movie. Cue a caption and its border together. V2 development is taking FreeJ further in this direction as a video mixer.</p><a :href="withBase('/guide/live.html')">Compose a show ↗</a></article>
        <article><h3>Work the cut</h3><p>Keep dialogue running under a picture edit. Audition the join, time a title to the frame, then render the mix from the saved sequence.</p><a :href="withBase('/guide/edit.html')">Edit an interview ↗</a></article>
      </div>
    </section>
    <section class="archive">
      <img :src="piksel" alt="Kysucix, Mr.Goil and Jaromil at Piksel in 2005" loading="lazy">
      <div><p class="foundry">Bergen, 2005 / Piksel</p><h2>Set the VeeJay Free!</h2><p>FreeJ’s first motto came out of dance theatre. Follow the people who took a performance instrument into installations, workshops and video sets.</p><a :href="withBase('/guide/history.html')">Read the project history ↗</a></div>
    </section>
  </main>
</template>
