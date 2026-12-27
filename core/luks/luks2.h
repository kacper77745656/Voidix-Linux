/* Reading and unlocking LUKS2 volumes (the standard Linux disk-encryption
   format, also readable by cryptsetup on any other Linux). Supported: the
   layout cryptsetup creates by default (luks2 keyslots with argon2id/i or
   pbkdf2, aes-xts-plain64, sha256 anti-forensic split, pbkdf2 digests). */
#ifndef VOIDIX_LUKS2_H
#define VOIDIX_LUKS2_H
#include <stdint.h>
#include <stddef.h>

#define LUKS2_MAX_SLOTS 32
#define LUKS2_MAX_KEY 64

struct luks2_slot {
	int id;
	unsigned key_size;          /* volume key bytes */
	int kdf;                    /* 1 argon2i, 2 argon2id, 3 pbkdf2 */
	unsigned time, memory, cpus, iterations;
	uint8_t salt[64];
	size_t salt_len;
	unsigned stripes;
	uint64_t area_offset, area_size;
	unsigned area_key_size;
	int digest;                 /* index into digests */
};

struct luks2_digest {
	unsigned iterations;
	uint8_t salt[64], digest[64];
	size_t salt_len, digest_len;
	int segment0;               /* applies to segment "0" */
};

struct luks2 {
	char uuid[40], label[48];
	uint64_t hdr_size;
	struct luks2_slot slot[LUKS2_MAX_SLOTS];
	int nslots;
	struct luks2_digest dig[8];
	int ndig;
	uint64_t seg_offset;        /* bytes */
	uint64_t seg_size;          /* bytes, 0 = up to the end of the device */
	uint64_t iv_tweak;          /* 512-byte units */
	unsigned sector_size;
	char cipher[32];            /* "aes-xts-plain64" */
};

/* Read and check the header (primary, or the secondary copy if the primary
   is damaged). Returns 0 or -1 with a reason in err. */
int luks2_read(int fd, struct luks2 *h, char *err, size_t errlen);
/* Quick check for the LUKS2 magic and a UUID match (uuid may be NULL). */
int luks2_probe(int fd, const char *uuid);
/* The value of a boot option ("name=value" on the kernel command line), "" if it is not there. */
void luks2_boot_option(const char *name, char *out, size_t n);

/* Find the block device that holds the LUKS2 volume with this UUID (looks at every disk and partition). Writes its
   path (/dev/...) and returns 0, or returns -1. */
int luks2_find(const char *uuid, char *path, size_t n);

/* Try the password on every keyslot. On success writes the volume key and
   returns its length; returns 0 for a wrong password, -1 on errors. */
int luks2_unlock(int fd, const struct luks2 *h, const char *pw, size_t pwlen,
		 uint8_t key[LUKS2_MAX_KEY], int *slot_used);
/* A person begins to type the password: fetch the memory that checking it will need (argon2_prepare). */
void luks2_prepare(const char *disk);
/* Change a password: the keyslot that the old password opens is replaced by one
   for the new password (fd must be open for writing). Crash-safe: the new
   keyslot is added and proven first, then the old one is removed, and at every
   moment a complete header copy exists. Returns 0 on success, 1 if the old
   password is wrong, -1 on errors (reason in err; when it fails nothing has
   changed, except for the message that says otherwise). */
int luks2_change_password(int fd, const char *oldpw, size_t oldlen, const char *newpw, size_t newlen,
			  char *err, size_t errlen);
/* Make a new, empty LUKS2 volume on fd (a disk, partition or file of dev_bytes bytes; everything on it is lost), with the
   layout cryptsetup makes: 16 MiB of headers, aes-xts-plain64 with a 512-bit key and 4096-byte sectors, one argon2id
   keyslot. memory is Argon2's memory in KiB (0 = a quarter of the RAM, at most 1 GiB); passes 0 = measured, so that one
   try takes about a second (at least 4). label may be NULL. The new volume is proven by opening it again. uuid gets
   the volume's id (37 bytes). Returns 0, or -1 with a reason in err. */
int luks2_format(int fd, uint64_t dev_bytes, const char *pw, size_t pwlen, const char *label,
		 unsigned memory, unsigned passes, char uuid[40], char *err, size_t errlen);

/* The dm-crypt table line for the data segment (device = "major:minor",
   dev_bytes = size of the partition). Returns 0 or -1. */
#define LUKS2_DM_DISCARDS 1
#define LUKS2_DM_NO_QUEUES 2
int luks2_dm_table(const struct luks2 *h, const uint8_t *key, unsigned keylen, const char *device,
		   uint64_t dev_bytes, int allow_discards, char *out, size_t outlen, uint64_t *sectors);

#endif
