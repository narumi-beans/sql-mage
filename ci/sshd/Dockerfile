# Test-only SSH server for tests/tst_ssh.cpp.
# ci/ssh-test-env.sh generates the keys into .ssh-test/ and builds this with that directory as context.
FROM alpine:3.20

RUN apk add --no-cache openssh-server \
    && adduser -D -s /bin/sh mage \
    && echo 'mage:magepass' | chpasswd \
    && mkdir -p /home/mage/.ssh

COPY id_ed25519_test.pub /home/mage/.ssh/authorized_keys
# A fixed test-only host key, so the entry ssh adds to known_hosts stays valid across rebuilds.
COPY ssh_host_ed25519_key_test /etc/ssh/ssh_host_ed25519_key
COPY ssh_host_ed25519_key_test.pub /etc/ssh/ssh_host_ed25519_key.pub

RUN chown -R mage:mage /home/mage/.ssh \
    && chmod 700 /home/mage/.ssh \
    && chmod 600 /home/mage/.ssh/authorized_keys /etc/ssh/ssh_host_ed25519_key \
    && printf '%s\n' \
        'HostKey /etc/ssh/ssh_host_ed25519_key' \
        'PermitRootLogin no' \
        'PasswordAuthentication yes' \
        'KbdInteractiveAuthentication no' \
        'PubkeyAuthentication yes' \
        'AllowTcpForwarding yes' \
        'MaxAuthTries 20' \
        > /etc/ssh/sshd_config.d/mage.conf

EXPOSE 22
CMD ["/usr/sbin/sshd", "-D", "-e"]
