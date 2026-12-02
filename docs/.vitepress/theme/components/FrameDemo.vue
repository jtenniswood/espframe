<script setup lang="ts">
import { withBase } from 'vitepress'
import { computed, onMounted, onUnmounted, ref, watch } from 'vue'

const photos = {
  lake: {
    src: 'dolomites-lake.webp',
    title: 'On Lago di Braies',
    alt: 'A wooden rowboat on a turquoise lake beneath the Dolomites',
    location: 'Lago di Braies, Italy',
    date: 'October 2016',
  },
  coast: {
    src: 'cornwall-coast.webp',
    title: 'Cliffs at Bedruthan',
    alt: 'Grassy cliffs above a sandy beach and surf at Bedruthan Steps',
    location: 'Cornwall, United Kingdom',
    date: 'July 2015',
  },
  pair: {
    src: 'dolomites-pair.webp',
    title: 'Two views from the same day',
    alt: 'Side-by-side views of the rocky lakeshore and St. Mary’s Chapel at Lago di Braies',
    location: 'Lago di Braies, Italy',
    date: 'August 2005',
  },
}

const sources = {
  'All photos': [photos.lake, photos.coast, photos.pair],
  Favorites: [photos.coast, photos.pair],
  Memories: [photos.pair, photos.lake],
}

const source = ref<keyof typeof sources>('All photos')
const index = ref(0)
const clockVisible = ref(true)
const playing = ref(false)
const asleep = ref(false)
const clock = ref('')
const swipePreview = ref<'idle' | 'loading' | 'showing'>('idle')
const slideshow = computed(() => sources[source.value])
const photo = computed(() => slideshow.value[index.value])
const nextPhoto = computed(() => slideshow.value[(index.value + 1) % slideshow.value.length])
const caption = computed(() => asleep.value ? 'Screen asleep' : photo.value.title)
const clockFormat = new Intl.DateTimeFormat('en-GB', {
  hour: '2-digit',
  minute: '2-digit',
  hourCycle: 'h23',
})

function move(direction: number) {
  swipePreview.value = 'idle'
  index.value = (index.value + direction + slideshow.value.length) % slideshow.value.length
}

function toggleSleep() {
  swipePreview.value = 'idle'
  asleep.value = !asleep.value
  lastTap = null
  if (asleep.value) playing.value = false
}

function togglePlayback() {
  swipePreview.value = 'idle'
  playing.value = !playing.value
}

function watchSwipe() {
  if (asleep.value || swipePreview.value !== 'idle') return
  playing.value = false
  if (window.matchMedia('(prefers-reduced-motion: reduce)').matches) {
    move(1)
    return
  }
  swipePreview.value = 'loading'
}

function startSwipePreview() {
  if (swipePreview.value === 'loading') swipePreview.value = 'showing'
}

function finishSwipePreview() {
  if (swipePreview.value === 'showing') move(1)
}

watch(source, () => {
  swipePreview.value = 'idle'
  index.value = 0
  lastTap = null
})

watch([playing, source], ([active], _, onCleanup) => {
  if (!active) return
  const timer = window.setInterval(() => move(1), 6000)
  onCleanup(() => window.clearInterval(timer))
})

let clockTimer: number

function updateClock() {
  clock.value = clockFormat.format(new Date())
}

onMounted(() => {
  updateClock()
  clockTimer = window.setInterval(updateClock, 1000)
})

onUnmounted(() => window.clearInterval(clockTimer))

let press: { id: number; x: number; y: number; time: number } | null = null
let lastTap: { x: number; y: number; time: number } | null = null

function startPress(event: PointerEvent) {
  if (!event.isPrimary || event.button !== 0) return
  press = { id: event.pointerId, x: event.clientX, y: event.clientY, time: event.timeStamp }
  const screen = event.currentTarget as HTMLElement
  screen.setPointerCapture(event.pointerId)
}

function cancelPress(event: PointerEvent) {
  if (press?.id !== event.pointerId) return
  press = null
  lastTap = null
}

function finishPress(event: PointerEvent) {
  if (press?.id !== event.pointerId) return
  const dx = event.clientX - press.x
  const dy = event.clientY - press.y
  const duration = event.timeStamp - press.time
  press = null

  if (!asleep.value && Math.abs(dx) >= 36 && Math.abs(dx) > Math.abs(dy)) {
    lastTap = null
    move(dx < 0 ? 1 : -1)
  } else if (Math.hypot(dx, dy) > 18) {
    lastTap = null
  } else if (asleep.value || duration >= 3000) {
    toggleSleep()
  } else if (
    lastTap && event.timeStamp - lastTap.time <= 350 &&
    Math.hypot(event.clientX - lastTap.x, event.clientY - lastTap.y) <= 24
  ) {
    lastTap = null
    move(1)
  } else {
    lastTap = { x: event.clientX, y: event.clientY, time: event.timeStamp }
  }
}

function activateScreen(event: MouseEvent) {
  // Keyboard and assistive-technology clicks have no corresponding pointer gesture.
  if (event.detail !== 0) return
  if (asleep.value) toggleSleep()
  else move(1)
}
</script>

<template>
  <section id="demo" class="frame-demo" tabindex="-1" aria-labelledby="demo-heading">
    <div class="frame-demo__intro">
      <h2 id="demo-heading">Try the slideshow</h2>
      <p id="frame-gestures">Swipe or double-tap to change photos. Hold for 3 seconds to sleep.</p>
    </div>
    <div class="frame-demo__display">
      <div class="frame-demo__stage">
        <div class="frame-demo__bezel">
          <button
            type="button"
            class="frame-demo__screen"
            :class="{ 'frame-demo__screen--asleep': asleep }"
            :aria-label="asleep ? 'Tap to wake the display' : 'Advance the slideshow'"
            aria-describedby="frame-gestures"
            @pointerdown="startPress"
            @pointerup="finishPress"
            @pointercancel="cancelPress"
            @lostpointercapture="cancelPress"
            @contextmenu.prevent
            @click="activateScreen"
          >
            <template v-if="!asleep">
              <span
                class="frame-demo__slides"
                :class="{ 'frame-demo__slides--swiping': swipePreview === 'showing' }"
              >
                <img :src="withBase('/frame-demo/' + photo.src)" :alt="photo.alt" width="1280" height="800" loading="lazy" draggable="false">
                <img
                  v-if="swipePreview !== 'idle'"
                  class="frame-demo__next-photo"
                  :src="withBase('/frame-demo/' + nextPhoto.src)"
                  alt=""
                  width="1280"
                  height="800"
                  draggable="false"
                  @load="startSwipePreview"
                  @error="swipePreview = 'idle'"
                >
              </span>
              <span class="frame-demo__overlay" aria-hidden="true">
                <span v-if="clockVisible && clock" class="frame-demo__clock">{{ clock }}</span>
                <span class="frame-demo__metadata">{{ photo.location }}<br>{{ photo.date }}</span>
              </span>
              <img
                v-if="swipePreview === 'showing'"
                class="frame-demo__swipe-hand"
                :src="withBase('/swipe-hand.png')"
                alt=""
                width="220"
                height="220"
                draggable="false"
                aria-hidden="true"
                @animationend="finishSwipePreview"
              >
            </template>
            <span v-else class="frame-demo__wake">Tap to wake</span>
          </button>
        </div>
      </div>

      <div class="frame-demo__toolbar">
        <div class="frame-demo__playback" role="group" aria-label="Slideshow controls">
          <button type="button" class="frame-demo__icon" aria-label="Previous photo" :disabled="asleep" @click="move(-1)">
            <span aria-hidden="true">‹</span>
          </button>
          <button
            type="button"
            class="frame-demo__icon"
            :aria-label="playing ? 'Pause slideshow' : 'Play slideshow'"
            :disabled="asleep"
            @click="togglePlayback"
          >
            <span :class="playing ? 'frame-demo__pause' : 'frame-demo__play'" aria-hidden="true"></span>
          </button>
          <button type="button" class="frame-demo__icon" aria-label="Next photo" :disabled="asleep" @click="move(1)">
            <span aria-hidden="true">›</span>
          </button>
        </div>
        <div class="frame-demo__filmstrip" role="group" aria-label="Choose a sample photo">
          <button
            v-for="(slide, position) in slideshow"
            :key="slide.src"
            type="button"
            :aria-label="slide.title"
            :aria-pressed="index === position"
            :disabled="asleep"
            @click="move(position - index)"
          >
            <img :src="withBase('/frame-demo/thumbnails/' + slide.src)" alt="" width="192" height="120" loading="lazy">
          </button>
        </div>
        <div class="frame-demo__options">
          <label class="frame-demo__source">
            <span class="frame-demo__sr-only">Photo source</span>
            <select v-model="source" :disabled="asleep">
              <option v-for="(_, name) in sources" :key="name">{{ name }}</option>
            </select>
          </label>
          <button type="button" :aria-pressed="clockVisible" :disabled="asleep" @click="clockVisible = !clockVisible">Clock</button>
          <button type="button" @click="toggleSleep">{{ asleep ? 'Wake' : 'Sleep' }}</button>
        </div>
      </div>

      <div class="frame-demo__details">
        <p :aria-live="playing ? 'off' : 'polite'" aria-atomic="true">
          <strong>{{ caption }}</strong>
          <span v-if="!asleep" class="frame-demo__sr-only">. {{ photo.alt }}. Photo {{ index + 1 }} of {{ slideshow.length }}.</span>
        </p>
        <div class="frame-demo__demo-actions">
          <button
            type="button"
            class="frame-demo__watch-swipe"
            :disabled="asleep"
            :aria-disabled="swipePreview !== 'idle' || asleep"
            @click="watchSwipe"
          >Watch a swipe</button>
          <a :href="withBase('/photo-credits')">Photo credits</a>
        </div>
      </div>
    </div>
  </section>
</template>
