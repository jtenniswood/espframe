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

<div class="frame-home">
  <div class="frame-home__wrap">
    <section class="frame-home__hero" aria-labelledby="home-heading">
      <div class="frame-home__intro">
        <p class="frame-home__eyebrow">Your Immich photo frame</p>
        <h1 id="home-heading">See more of the photos you keep.</h1>
        <p class="frame-home__lead">Turn a 10.1-inch touchscreen into a digital frame for the albums, favorites, and memories in your own <a href="https://immich.app/">Immich</a> library.</p>
        <div class="frame-home__actions">
          <a class="frame-home__button frame-home__button--primary" :href="withBase('/install')">Install EspFrame</a>
          <a class="frame-home__button" href="#demo">Try the demo</a>
        </div>
      </div>
      <FrameDemo />
    </section>
    <section class="frame-home__features" aria-labelledby="features-heading">
      <div class="frame-home__section-heading">
        <h2 id="features-heading">Make the slideshow yours.</h2>
        <p id="privacy">EspFrame connects directly to your Immich server and can run entirely on your own network. It does not upload photos or require a cloud account, hosted service, or separate bridge service. Home Assistant is optional.</p>
      </div>
      <div class="frame-home__feature-grid">
        <article>
          <h3>Choose what comes up</h3>
          <p>Combine albums, people, tags, favorites, ratings, locations, and exclusions with Smart Photo Filters. Use Memories to see photos from this day in years past.</p>
          <a :href="withBase('/photo-sources')">Photo sources and filters</a>
        </article>
        <article>
          <h3>Pair your portraits</h3>
          <p>Portrait Pairing shows portrait photos taken on the same day side-by-side. Widen the date range to give EspFrame more photos to pair.</p>
          <a :href="withBase('/photo-sources#portrait-pairing')">Portrait pairing</a>
        </article>
        <article>
          <h3>Set it for the room</h3>
          <p>You can set daytime and night-time brightness levels separately. Use Screen Scheduling for bedtime, Night Tone to warm the screen between sunset and sunrise, and a Clock Overlay to show the current time.</p>
          <div class="frame-home__feature-links">
            <a :href="withBase('/screen-settings')">Screen settings</a>
            <a :href="withBase('/screen-tone')">Display Tone Adjustment</a>
          </div>
        </article>
      </div>
    </section>
    <section class="frame-home__setup" aria-labelledby="setup-heading">
      <img :src="withBase('/espframe.png')" alt="EspFrame displaying Immich photos on a Guition ESP32-P4 touchscreen" width="1024" height="828" loading="lazy">
      <div class="frame-home__setup-copy">
        <h2 id="setup-heading">Build your own frame.</h2>
        <ol>
          <li>Get a 10.1-inch Guition ESP32-P4 <strong>JC8012P4A1</strong> display. Check the <a :href="withBase('/screens')">supported revisions</a>, <a href="https://s.click.aliexpress.com/e/_c3KMTQsB">find a panel</a>, or <a href="https://makerworld.com/en/models/2490049-guition-p4-10inch-screen-stand#profileId-2736046">print a stand</a>.</li>
          <li>Use a USB-C data cable (not a charge-only cable) and a desktop computer running Chrome or Edge with Web Serial to install the ESPHome firmware. Safari and Firefox lack Web Serial support.</li>
          <li>Connect to WiFi and enter your Immich server URL and <a :href="withBase('/api-key')">Immich API key</a>. Read-only permissions are recommended.</li>
        </ol>
        <a class="frame-home__button frame-home__button--primary" :href="withBase('/install')">Open the installation guide</a>
      </div>
    </section>
    <footer class="frame-home__footer">
      <a :href="withBase('/faq')">FAQ</a>
      <a :href="withBase('/home-assistant')">Home Assistant integration</a>
      <a href="https://github.com/jtenniswood/espframe">GitHub</a>
      <a class="frame-home__support" href="https://www.buymeacoffee.com/jtenniswood">Support EspFrame</a>
    </footer>
  </div>
</div>
