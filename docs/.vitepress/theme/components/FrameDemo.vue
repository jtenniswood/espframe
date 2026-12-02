<script setup lang="ts">
import { withBase } from 'vitepress'
import { computed, onMounted, onUnmounted, ref, watch } from 'vue'

const photos = [
  {
    src: '/demo-gin-and-woodpile.webp',
    alt: 'Gin bottles and tasting glasses on the left, a stack of cut logs on the right',
    location: 'London, United Kingdom',
    date: 'November 2019',
  },
  {
    src: '/demo-colosseum.webp',
    alt: 'Inside the Colosseum, with visitors on the arena floor below rows of stone arches',
    location: 'Rome, Italy',
    date: 'October 2019',
  },
  {
    src: '/demo-dog-portraits.webp',
    alt: 'Two side-by-side portraits of a tan dog wearing a blue collar',
    location: 'At home',
    date: 'December 2026',
  },
  {
    src: '/demo-pebble-beach.webp',
    alt: 'A pebble beach with weathered wooden fencing beneath a cloud-dotted blue sky',
    location: 'South Coast, United Kingdom',
    date: 'September 2018',
  },
]

const photoSizes = '(min-width: 1020px) 910px, calc(91vw - 14px)'
const swipeDelay = 2000
const dragThreshold = 8
const swipeThreshold = 36
const screen = ref<HTMLButtonElement | null>(null)
const track = ref<HTMLElement | null>(null)
const index = ref(0)
const asleep = ref(false)
const clock = ref('')
const announcement = ref('')
const screenVisible = ref(false)
const pageVisible = ref(false)
const reducedMotion = ref(false)
const keyboardFocused = ref(false)
const press = ref<{
  id: number
  x: number
  y: number
  time: number
  width: number
  axis: 'pending' | 'horizontal' | 'vertical'
} | null>(null)
const dragOffset = ref(0)
const settling = ref(false)
const swipePreview = ref<'idle' | 'loading' | 'showing'>('idle')
const photo = computed(() => photos[index.value])
const visiblePhotos = computed(() => (screenVisible.value ? [0, 1, -1] : [0]).map(offset => ({
  offset,
  photo: photos[photoIndex(offset)],
})))
const canAutoSwipe = computed(() =>
  screenVisible.value && pageVisible.value && !reducedMotion.value &&
  !keyboardFocused.value && !press.value && !settling.value && !asleep.value
)
const clockFormat = new Intl.DateTimeFormat('en-GB', {
  hour: '2-digit',
  minute: '2-digit',
  hourCycle: 'h23',
})

function photoIndex(offset: number) {
  return (index.value + offset + photos.length) % photos.length
}

function photoSrcset(src: string) {
  const smaller = src.replace(/\.webp$/, '-800.webp')
  return `${withBase(smaller)} 800w, ${withBase(src)} 1280w`
}

function move(direction: number) {
  swipePreview.value = 'idle'
  index.value = photoIndex(direction)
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
  if (swipePreview.value !== 'loading') return
  const next = track.value?.querySelector<HTMLImageElement>('.frame-demo__next-photo')
  if (next?.complete) swipePreview.value = next.naturalWidth ? 'showing' : 'idle'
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
  const timer = window.setTimeout(() => {
    swipePreview.value = 'loading'
    startSwipePreview()
  }, swipeDelay)
  onCleanup(() => window.clearTimeout(timer))
})

let clockTimer: number
let observer: IntersectionObserver
let motionPreference: MediaQueryList
let dragAnimation: Animation | undefined

function updateClock() {
  clock.value = clockFormat.format(new Date())
}

function updateVisibility() {
  pageVisible.value = !document.hidden
}

function updateMotionPreference() {
  reducedMotion.value = motionPreference.matches
  if (reducedMotion.value) dragAnimation?.finish()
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
  dragAnimation?.cancel()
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
  if (!event.isPrimary || event.button !== 0 || settling.value) return
  keyboardFocused.value = false
  const screen = event.currentTarget as HTMLElement
  press.value = {
    id: event.pointerId,
    x: event.clientX,
    y: event.clientY,
    time: event.timeStamp,
    width: screen.clientWidth,
    axis: 'pending',
  }
  screen.setPointerCapture(event.pointerId)
}

function drag(event: PointerEvent) {
  const gesture = press.value
  if (gesture?.id !== event.pointerId || asleep.value) return

  const dx = event.clientX - gesture.x
  const dy = event.clientY - gesture.y
  if (gesture.axis === 'pending' && Math.max(Math.abs(dx), Math.abs(dy)) >= dragThreshold) {
    gesture.axis = Math.abs(dx) > Math.abs(dy) ? 'horizontal' : 'vertical'
  }
  if (gesture.axis === 'horizontal') {
    dragOffset.value = Math.max(-100, Math.min(100, 100 * dx / gesture.width))
  }
}

function settleDrag(direction: number) {
  const target = -direction * 100
  const finish = () => {
    dragOffset.value = 0
    settling.value = false
    if (direction) moveManually(direction)
  }
  if (reducedMotion.value || !track.value || dragOffset.value === target) {
    finish()
    return
  }

  settling.value = true
  const animation = track.value.animate([
    { transform: `translateX(${dragOffset.value}%)` },
    { transform: `translateX(${target}%)` },
  ], { duration: 230, easing: 'ease-out', fill: 'forwards' })
  dragAnimation = animation
  animation.onfinish = () => {
    finish()
    animation.cancel()
    dragAnimation = undefined
  }
}

function cancelPress(event: PointerEvent) {
  if (press.value?.id !== event.pointerId) return
  press.value = null
  lastTap = null
  settleDrag(0)
}

function finishPress(event: PointerEvent) {
  const gesture = press.value
  if (gesture?.id !== event.pointerId) return
  const dx = event.clientX - gesture.x
  const dy = event.clientY - gesture.y
  const duration = event.timeStamp - gesture.time
  drag(event)
  press.value = null

  if (gesture.axis === 'horizontal') {
    lastTap = null
    const direction = dx < 0 ? 1 : -1
    settleDrag(Math.abs(dx) >= swipeThreshold ? direction : 0)
  } else if (gesture.axis === 'vertical' || Math.hypot(dx, dy) > 18) {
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
  if (event.detail !== 0 || press.value || settling.value) return
  keyboardFocused.value = true
  if (asleep.value) toggleSleep()
  else moveManually(1)
}
</script>

<template>
  <section id="demo" class="frame-demo" tabindex="-1" aria-labelledby="demo-heading">
    <div class="frame-demo__intro">
      <h2 id="demo-heading">Try the slideshow</h2>
      <p id="frame-gestures">Drag, swipe, or double-tap to change photos. Hold for 3 seconds to sleep.</p>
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
            @pointermove="drag"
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
                ref="track"
                class="frame-demo__slides"
                :class="{
                  'frame-demo__slides--swiping': swipePreview === 'showing',
                  'frame-demo__slides--dragging': dragOffset !== 0 || settling,
                }"
                :style="{ '--drag-offset': `${dragOffset}%` }"
              >
                <img
                  v-for="slide in visiblePhotos"
                  :key="slide.photo.src"
                  :class="{ 'frame-demo__next-photo': slide.offset === 1 }"
                  :style="{ left: `${slide.offset * 100}%` }"
                  :src="withBase(slide.photo.src)"
                  :srcset="photoSrcset(slide.photo.src)"
                  :sizes="photoSizes"
                  :alt="slide.offset === 0 ? slide.photo.alt : ''"
                  width="1280"
                  height="800"
                  :loading="slide.offset === 0 ? 'lazy' : 'eager'"
                  draggable="false"
                  @load="startSwipePreview"
                  @error="startSwipePreview"
                >
              </span>
              <span class="frame-demo__overlay" aria-hidden="true">
                <span v-if="clock" class="frame-demo__clock">{{ clock }}</span>
                <span v-if="photo.location || photo.date" class="frame-demo__metadata">{{ photo.location }}<br v-if="photo.location && photo.date">{{ photo.date }}</span>
              </span>
              <img
                v-if="screenVisible"
                class="frame-demo__swipe-hand"
                :class="{ 'frame-demo__swipe-hand--swiping': swipePreview === 'showing' }"
                :src="withBase('/swipe-hand.svg')"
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
