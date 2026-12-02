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
        <div class="frame-home__actions">
          <a class="frame-home__button" :href="withBase('/install')">Install EspFrame</a>
          <a class="frame-home__jump" href="#demo">Try the demo</a>
        </div>
      </div>
      <img class="frame-home__hardware-photo" :src="withBase('/espframe.png')" alt="EspFrame displaying Immich photos on a Guition ESP32-P4 touchscreen" width="1024" height="828" fetchpriority="high">
    </div>
  </section>
  <div class="frame-home__wrap">
    <section class="frame-home__features" aria-labelledby="features">
      <div class="frame-home__section-heading">

## What you can show {#features}

<p id="privacy">EspFrame connects directly to your Immich server and can run entirely on your own network. It does not upload photos or require a cloud account, hosted service, or separate bridge service. <a :href="withBase('/home-assistant')">Home Assistant</a> is optional.</p>
      </div>
      <div class="frame-home__feature-grid">
        <article>
          <h3>Albums and memories</h3>
          <p>Combine albums, people, tags, favorites, ratings, locations, and exclusions with Smart Photo Filters. Use Memories to see photos from this day in years past.</p>
          <a :href="withBase('/photo-sources')">Photo sources and filters</a>
        </article>
        <article>
          <h3>Portrait pairs</h3>
          <p>Portrait Pairing shows portrait photos taken on the same day side-by-side. Widen the date range to give EspFrame more photos to pair.</p>
          <a :href="withBase('/photo-sources#portrait-pairing')">Portrait pairing</a>
        </article>
        <article>
          <h3>Screen settings</h3>
          <p>You can set daytime and night-time brightness levels separately. Use Screen Scheduling for bedtime, Night Tone to warm the screen between sunset and sunrise, and a Clock Overlay to show the current time.</p>
          <div class="frame-home__feature-links">
            <a :href="withBase('/screen-settings')">Screen settings</a>
            <a :href="withBase('/screen-tone')">Display Tone Adjustment</a>
          </div>
        </article>
      </div>
    </section>
    <FrameDemo />
    <section class="frame-home__setup" aria-labelledby="get-started">

## Build your own frame. {#get-started}

<div>
<ol id="what-you-need">
          <li id="where-to-buy">Get a 10.1-inch Guition ESP32-P4 <strong>JC8012P4A1</strong> display. Check the <a :href="withBase('/screens')">supported revisions</a>, <a href="https://s.click.aliexpress.com/e/_c3KMTQsB">find a panel</a>, or <a href="https://makerworld.com/en/models/2490049-guition-p4-10inch-screen-stand#profileId-2736046">print a stand</a>.</li>
          <li>Use a USB-C data cable (not a charge-only cable) and a desktop computer running Chrome or Edge with Web Serial to install the ESPHome firmware. Safari and Firefox lack Web Serial support.</li>
          <li>Connect to WiFi and enter your Immich server URL and <a :href="withBase('/api-key')">Immich API key</a>. Read-only permissions are recommended.</li>
        </ol>
        <a class="frame-home__button" :href="withBase('/install')">Open the installation guide</a>
      </div>
    </section>
    <section class="frame-home__faq" aria-labelledby="faq">
      <div>

## Frequently asked questions {#faq}

<p><a class="frame-home__jump" :href="withBase('/faq')">Read the full FAQ</a></p>
      </div>
      <div class="frame-home__faq-list">
        <details>
          <summary>Which display do I need?</summary>
          <p>EspFrame supports the 10.1-inch Guition ESP32-P4 JC8012P4A1 touchscreen. <a :href="withBase('/screens')">Check the supported revisions</a> before buying or installing firmware.</p>
        </details>
        <details>
          <summary>Do I need an Immich server?</summary>
          <p>Yes. The frame needs to reach your self-hosted Immich server and use an <a :href="withBase('/api-key')">Immich API key with read-only permissions</a> to retrieve photos.</p>
        </details>
        <details>
          <summary>Do I need Home Assistant?</summary>
          <p>No. The frame connects directly to Immich. You can add <a :href="withBase('/home-assistant')">Home Assistant</a> if you want to control the frame from your dashboard.</p>
        </details>
        <details>
          <summary>Can I choose which photos appear?</summary>
          <p>Yes. Choose albums, favorites, or On This Day memories, or combine <a :href="withBase('/photo-sources')">filters</a> for people, tags, locations, and more.</p>
        </details>
        <details>
          <summary>Do my photos stay on my network?</summary>
          <p>Yes, if your Immich server is on your local network. The frame pulls thumbnails and metadata from the server URL you configure and <a href="#privacy">doesn’t upload your photos</a>.</p>
        </details>
      </div>
    </section>
    <footer id="support-this-project" class="frame-home__footer">
      <a href="https://www.buymeacoffee.com/jtenniswood">Support EspFrame</a>
    </footer>
  </div>
</main>
