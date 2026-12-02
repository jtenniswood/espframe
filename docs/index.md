---
title: EspFrame for Immich – ESP32 Digital Photo Frame
titleTemplate: :title
description: Turn a 10.1-inch Guition touchscreen into a digital photo frame for your self-hosted Immich library. Try the slideshow demo or install EspFrame.
layout: page
sidebar: false
marketingHome: true
---

<script setup>
import { withBase } from 'vitepress'
import FrameDemo from './.vitepress/theme/components/FrameDemo.vue'
import './.vitepress/theme/home.css'
</script>

<main class="frame-home">
  <section class="frame-home__hero" aria-labelledby="espframe-for-immich">
    <div class="frame-home__wrap frame-home__hero-layout">
      <div class="frame-home__intro">

# A photo frame *for Immich* {#espframe-for-immich}

<p id="what-espframe-does" class="frame-home__lead">Show albums, favorites, and On This Day memories on a 10.1-inch Guition touchscreen. EspFrame gets the photos directly from your own <a href="https://immich.app/">Immich</a> server.</p>
        <div id="what-you-need" class="frame-home__actions">
          <a id="get-started" class="frame-home__button" :href="withBase('/install')">Install EspFrame</a>
          <a class="frame-home__button frame-home__button--secondary" href="#demo">Try the demo</a>
        </div>
      </div>
      <img class="frame-home__hardware-photo" :src="withBase('/espframe.png')" alt="EspFrame displaying Immich photos on a Guition ESP32-P4 touchscreen" width="1024" height="828" fetchpriority="high">
    </div>
  </section>
  <div class="frame-home__wrap">
    <section class="frame-home__features" aria-labelledby="features">

## Features {#features}

<div class="frame-home__feature-grid">
        <article>
          <h3>Albums and memories</h3>
          <p>Combine albums, people, tags, favorites, ratings, locations, and exclusions with Smart Photo Filters. Use Memories to see photos from this day in years past.</p>
          <a class="frame-home__button" :href="withBase('/photo-sources')">Photo sources and filters</a>
        </article>
        <article>
          <h3>Portrait pairs</h3>
          <p>Portrait Pairing shows portrait photos taken on the same day side-by-side. Widen the date range to give EspFrame more photos to pair.</p>
          <a class="frame-home__button" :href="withBase('/photo-sources#portrait-pairing')">Portrait pairing</a>
        </article>
        <article>
          <h3>Screen settings</h3>
          <p>You can set daytime and night-time brightness levels separately. Use Screen Scheduling for bedtime, Night Tone to warm the screen between sunset and sunrise, and a Clock Overlay to show the current time.</p>
          <a class="frame-home__button" :href="withBase('/screen-settings')">Screen settings</a>
        </article>
        <article>
          <h3>Touch controls</h3>
          <p>Swipe to browse photos, double-tap to skip ahead, or hold to put the frame to sleep.</p>
          <a class="frame-home__button" :href="withBase('/touch-controls')">Touch gestures</a>
        </article>
        <article>
          <h3>Slideshow style</h3>
          <p>Set how long each photo stays on screen. Choose a fade or slide, and decide whether to fill the frame or show the whole photo.</p>
          <a class="frame-home__button" :href="withBase('/photo-sources#photo-display')">Slideshow settings</a>
        </article>
        <article>
          <h3>Photo details</h3>
          <p>See where and when a photo was taken. Show the date or how long ago it was, and turn off either detail for a simpler display.</p>
          <a class="frame-home__button" :href="withBase('/photo-sources#metadata')">Photo captions</a>
        </article>
      </div>
    </section>
    <FrameDemo />
    <section class="frame-home__faq" aria-labelledby="faq">
      <div>

## Frequently asked questions {#faq}

<p><a class="frame-home__button" :href="withBase('/faq')">Read the full FAQ</a></p>
      </div>
      <div class="frame-home__faq-list">
        <details id="where-to-buy">
          <summary>Which display do I need?</summary>
          <p>EspFrame supports the 10.1-inch Guition ESP32-P4 JC8012P4A1 touchscreen. <a :href="withBase('/screens')">Check the supported revisions</a> before buying or installing firmware. <a href="https://s.click.aliexpress.com/e/_c3KMTQsB">Buy the screen on AliExpress</a>.</p>
        </details>
        <details>
          <summary>Do I need an Immich server?</summary>
          <p>Yes. Immich is an open-source app for backing up and organizing photos and videos on your own server. Follow the <a href="https://docs.immich.app/overview/quick-start/">Immich quick start</a> to set up your server, then <a :href="withBase('/api-key')">create a read-only API key</a> so EspFrame can display your photos.</p>
        </details>
        <details>
          <summary>Can I choose which photos appear?</summary>
          <p>Yes. Choose albums, favorites, or On This Day memories, or combine <a :href="withBase('/photo-sources')">filters</a> for people, tags, locations, and more.</p>
        </details>
        <details>
          <summary id="privacy">Do my photos stay on my network?</summary>
          <p>Yes. Your slideshow is completely local when EspFrame connects to Immich on your own network. Your photos and their details never leave your network.</p>
        </details>
      </div>
    </section>
    <footer id="support-this-project" class="frame-home__footer">
      <a :href="withBase('/photo-credits')">Demo photo credits</a>
      <a href="https://www.buymeacoffee.com/jtenniswood">Support EspFrame</a>
    </footer>
  </div>
</main>
