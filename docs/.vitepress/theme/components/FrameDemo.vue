<script setup lang="ts">
import { withBase } from 'vitepress'
import { computed, onMounted, onUnmounted, ref, watch } from 'vue'

const photos = [
  {
    src: 'dolomites-lake.webp',
    alt: 'A wooden rowboat on a turquoise lake beneath the Dolomites',
    location: 'Lago di Braies, Italy',
    date: 'October 2016',
  },
  {
    src: 'cornwall-coast.webp',
    alt: 'Grassy cliffs above a sandy beach and surf at Bedruthan Steps',
    location: 'Cornwall, United Kingdom',
    date: 'July 2015',
  },
  {
    src: 'dolomites-pair.webp',
    alt: 'Side-by-side views of the rocky lakeshore and St. Mary’s Chapel at Lago di Braies',
    location: 'Lago di Braies, Italy',
    date: 'August 2005',
  },
]

const swipeDelay = 2000
const screen = ref<HTMLButtonElement | null>(null)
const index = ref(0)
const asleep = ref(false)
const clock = ref('')
const announcement = ref('')
const screenVisible = ref(false)
const pageVisible = ref(false)
const reducedMotion = ref(false)
const keyboardFocused = ref(false)
const press = ref<{ id: number; x: number; y: number; time: number } | null>(null)
const swipePreview = ref<'idle' | 'loading' | 'showing'>('idle')
const photo = computed(() => photos[index.value])
const nextPhoto = computed(() => photos[(index.value + 1) % photos.length])
const canAutoSwipe = computed(() =>
  screenVisible.value && pageVisible.value && !reducedMotion.value &&
  !keyboardFocused.value && !press.value && !asleep.value
)
const clockFormat = new Intl.DateTimeFormat('en-GB', {
  hour: '2-digit',
  minute: '2-digit',
  hourCycle: 'h23',
})

function move(direction: number) {
  swipePreview.value = 'idle'
  index.value = (index.value + direction + photos.length) % photos.length
}

function moveManually(direction: number) {
  move(direction)
  announcement.value = photo.value.alt
}

function toggleSleep() {
  swipePreview.value = 'idle'
  asleep.value = !asleep.value
  lastTap = null
  announcement.value = asleep.value ? 'Screen asleep.' : photo.value.alt
}

function startSwipePreview() {
  if (swipePreview.value === 'loading') swipePreview.value = 'showing'
}

function finishSwipePreview() {
  if (swipePreview.value !== 'showing') return
  move(1)
  announcement.value = ''
}

watch([canAutoSwipe, swipePreview, index], ([allowed, state], _, onCleanup) => {
  if (!allowed) {
    swipePreview.value = 'idle'
    return
  }
  if (state !== 'idle') return
  const timer = window.setTimeout(() => { swipePreview.value = 'loading' }, swipeDelay)
  onCleanup(() => window.clearTimeout(timer))
})

let clockTimer: number
let observer: IntersectionObserver
let motionPreference: MediaQueryList

function updateClock() {
  clock.value = clockFormat.format(new Date())
}

function updateVisibility() {
  pageVisible.value = !document.hidden
}

function updateMotionPreference() {
  reducedMotion.value = motionPreference.matches
}

onMounted(() => {
  updateClock()
  clockTimer = window.setInterval(updateClock, 1000)
  updateVisibility()
  document.addEventListener('visibilitychange', updateVisibility)
  motionPreference = window.matchMedia('(prefers-reduced-motion: reduce)')
  updateMotionPreference()
  motionPreference.addEventListener('change', updateMotionPreference)
  observer = new IntersectionObserver(([entry]) => {
    screenVisible.value = entry.isIntersecting
  })
  if (screen.value) observer.observe(screen.value)
})

onUnmounted(() => {
  window.clearInterval(clockTimer)
  document.removeEventListener('visibilitychange', updateVisibility)
  motionPreference.removeEventListener('change', updateMotionPreference)
  observer.disconnect()
})

let lastTap: { x: number; y: number; time: number } | null = null

function focusScreen(event: FocusEvent) {
  keyboardFocused.value = (event.currentTarget as HTMLButtonElement).matches(':focus-visible')
}

function startPress(event: PointerEvent) {
  if (!event.isPrimary || event.button !== 0) return
  keyboardFocused.value = false
  press.value = { id: event.pointerId, x: event.clientX, y: event.clientY, time: event.timeStamp }
  const screen = event.currentTarget as HTMLElement
  screen.setPointerCapture(event.pointerId)
}

function cancelPress(event: PointerEvent) {
  if (press.value?.id !== event.pointerId) return
  press.value = null
  lastTap = null
}

function finishPress(event: PointerEvent) {
  const gesture = press.value
  if (gesture?.id !== event.pointerId) return
  const dx = event.clientX - gesture.x
  const dy = event.clientY - gesture.y
  const duration = event.timeStamp - gesture.time
  press.value = null

  if (!asleep.value && Math.abs(dx) >= 36 && Math.abs(dx) > Math.abs(dy)) {
    lastTap = null
    moveManually(dx < 0 ? 1 : -1)
  } else if (Math.hypot(dx, dy) > 18) {
    lastTap = null
  } else if (asleep.value || duration >= 3000) {
    toggleSleep()
  } else if (
    lastTap && event.timeStamp - lastTap.time <= 350 &&
    Math.hypot(event.clientX - lastTap.x, event.clientY - lastTap.y) <= 24
  ) {
    lastTap = null
    moveManually(1)
  } else {
    lastTap = { x: event.clientX, y: event.clientY, time: event.timeStamp }
  }
}

function activateScreen(event: MouseEvent) {
  // Keyboard and assistive-technology clicks have no corresponding pointer gesture.
  if (event.detail !== 0) return
  keyboardFocused.value = true
  if (asleep.value) toggleSleep()
  else moveManually(1)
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
            ref="screen"
            type="button"
            class="frame-demo__screen"
            :class="{ 'frame-demo__screen--asleep': asleep }"
            :aria-label="asleep ? 'Tap to wake the display' : 'Advance the slideshow'"
            aria-describedby="frame-gestures"
            @pointerdown="startPress"
            @pointerup="finishPress"
            @pointercancel="cancelPress"
            @lostpointercapture="cancelPress"
            @focus="focusScreen"
            @blur="keyboardFocused = false"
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
                <span v-if="clock" class="frame-demo__clock">{{ clock }}</span>
                <span class="frame-demo__metadata">{{ photo.location }}<br>{{ photo.date }}</span>
              </span>
              <img
                v-if="screenVisible"
                class="frame-demo__swipe-hand"
                :class="{ 'frame-demo__swipe-hand--swiping': swipePreview === 'showing' }"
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

      <p class="frame-demo__sr-only" aria-live="polite">{{ announcement }}</p>
    </div>
  </section>
</template>
