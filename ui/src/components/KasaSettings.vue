<template>
  <form v-if="KasaSettingsStore.hasKasaSettings && KasaSettingsStore.supported" class="mt-8 border-t border-gray-200 pt-8" @submit.prevent="submitForm">
    <div>
      <h3 class="text-lg font-medium leading-6 text-gray-900">{{ $t("kasa_settings.header") }}</h3>
      <p class="mt-1 text-sm text-gray-500">{{ $t("kasa_settings.desc") }}</p>
    </div>

    <div class="my-3 sm:max-w-md">
      <label for="kasa-username" class="block text-sm font-medium leading-6 text-gray-900">{{ $t("kasa_settings.username") }}</label>
      <div class="mt-2">
        <input type="email" name="kasa-username" id="kasa-username" autocomplete="off" maxlength="95"
               class="block w-full rounded-md border-0 py-1.5 text-gray-900 shadow-sm ring-1 ring-inset ring-gray-300 placeholder:text-gray-400 focus:ring-2 focus:ring-inset focus:ring-indigo-600 sm:text-sm sm:leading-6"
               v-model="username" />
      </div>
    </div>

    <div class="my-3 sm:max-w-md">
      <label for="kasa-password" class="block text-sm font-medium leading-6 text-gray-900">{{ $t("kasa_settings.password") }}</label>
      <div class="mt-2">
        <input type="password" name="kasa-password" id="kasa-password" autocomplete="new-password"
               class="block w-full rounded-md border-0 py-1.5 text-gray-900 shadow-sm ring-1 ring-inset ring-gray-300 placeholder:text-gray-400 focus:ring-2 focus:ring-inset focus:ring-indigo-600 sm:text-sm sm:leading-6"
               v-model="password" aria-describedby="kasa-password-description"
               :placeholder="KasaSettingsStore.hasPassword ? $t('kasa_settings.password_set') : ''" />
      </div>
      <p class="mt-2 text-sm text-gray-500" id="kasa-password-description">{{ $t("kasa_settings.password_desc") }}</p>
    </div>

    <div v-if="KasaSettingsStore.devices.length > 0" class="my-4">
      <h4 class="text-sm font-medium text-gray-900">{{ $t("kasa_settings.devices_header") }}</h4>
      <ul class="mt-2 divide-y divide-gray-200 text-sm sm:max-w-2xl">
        <li v-for="device in KasaSettingsStore.devices" :key="device.mac" class="flex flex-wrap justify-between gap-x-4 py-2">
          <span class="text-gray-900">{{ device.model }} <span class="text-gray-500">{{ device.mac }} &middot; {{ device.ip }}</span></span>
          <span :class="device.status === 'ok' ? 'text-green-700' : (device.status === 'pending' ? 'text-gray-500' : 'text-red-700')">{{ statusText(device) }}</span>
        </li>
      </ul>
    </div>

    <div class="pt-2">
      <p v-if="KasaSettingsStore.kasaSettingsUpdateError" role="alert" class="mb-3 text-sm text-red-700">{{ $t("kasa_settings.save_failed") }}</p>
      <p v-else-if="settingsSaved" role="status" class="mb-3 text-sm text-green-700">{{ $t("kasa_settings.saved") }}</p>
      <div class="flex justify-end">
        <button v-if="KasaSettingsStore.hasPassword" type="button" :disabled="saving" @click="forgetAccount"
                class="inline-flex justify-center rounded-md border border-gray-300 bg-white py-2 px-4 text-sm font-medium text-gray-700 shadow-sm hover:bg-gray-50 focus:outline-none focus:ring-2 focus:ring-indigo-500 focus:ring-offset-2 disabled:opacity-50">{{ $t("kasa_settings.forget") }}</button>
        <button type="submit" :disabled="saving || username === '' || password === ''"
                class="ml-3 inline-flex justify-center rounded-md border border-transparent bg-indigo-600 py-2 px-4 text-sm font-medium text-white shadow-sm hover:bg-indigo-700 focus:outline-none focus:ring-2 focus:ring-indigo-500 focus:ring-offset-2 disabled:opacity-50">{{ $t("kasa_settings.save") }}</button>
      </div>
    </div>
  </form>
</template>

<script setup>
import { useKasaSettingsStore } from "@/stores/KasaSettingsStore";
import { i18n } from "@/i18n";
import { onMounted, onUnmounted, ref } from "vue";

let KasaSettingsStore = useKasaSettingsStore();  // Updated in KasaSettings.vue

let username = ref("");
let password = ref("");
let settingsSaved = ref(false);
let saving = ref(false);
let refreshTimer = null;

onMounted(() => {
  // Retrieve initial data
  KasaSettingsStore.getKasaSettings().then(() => {
    username.value = KasaSettingsStore.username;
  });
});

onUnmounted(() => {
  if (refreshTimer) clearTimeout(refreshTimer);
});

function statusText(device) {
  if (device.status === "unsupported") {
    return i18n.global.t("kasa_settings.status_unsupported", { encryption: device.encryption });
  }
  const key = "kasa_settings.status_" + device.status;
  return i18n.global.te(key) ? i18n.global.t(key) : device.status;
}

async function save(newUsername, newPassword) {
  if (saving.value) return;
  saving.value = true;
  settingsSaved.value = false;
  try {
    settingsSaved.value = await KasaSettingsStore.setKasaSettings(newUsername, newPassword);
    if (settingsSaved.value) {
      username.value = newUsername;
      password.value = "";
      // The controller signs in to each switch in the background. Give it a moment, then show how it got on.
      if (refreshTimer) clearTimeout(refreshTimer);
      refreshTimer = setTimeout(() => KasaSettingsStore.getKasaSettings(), 5000);
    }
  } finally {
    saving.value = false;
  }
}

async function submitForm() {
  await save(username.value.trim(), password.value);
}

async function forgetAccount() {
  await save("", "");
}

</script>

<style scoped>

</style>
